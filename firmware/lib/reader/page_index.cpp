#include "page_index.h"
#include "types.h"

#include <cstdio>
#include <cstring>

namespace reader {

namespace {

using PageLengths = uint16_t[PageIndex::kCacheCap];
constexpr uint32_t kMaxPageBytes = PageLayout::kMaxLinesCap * (TextPaginator::kMaxLineBytes + 4u);
static_assert(kMaxPageBytes <= UINT16_MAX);
constexpr uint32_t kPointBytes = sizeof(uint32_t) * PageIndex::kCheckpoints;
static_assert(sizeof(PageLengths) + kPointBytes == 512u);

uint32_t checkpointStride(uint32_t pages) {
    uint32_t stride = 4;
    while ((pages - 1u) / stride >= PageIndex::kCheckpoints) stride *= 2;
    return stride;
}

}  // namespace

uint32_t PageIndex::computeHeaderCrc(const Header& h) {
    return core::checksum32(reinterpret_cast<const uint8_t*>(&h), offsetof(Header, headerCrc));
}

uint32_t PageIndex::windowOffset(uint32_t page) const {
    uint32_t offset = header_.nextOffset;
    for (uint32_t p = indexedPages(); p > page;)
        offset -= lengths_[--p % kCacheCap];
    return offset;
}

void PageIndex::storePoint(uint32_t page, uint32_t offset) {
    const uint32_t within = page & (stride_ - 1u);
    if (!within) points_[page / stride_] = offset;
    else if (within == stride_ / 2u) points_[kCheckpoints + page / stride_] = offset;
}

void PageIndex::storeWindowPoints() {
    uint32_t offset = header_.nextOffset;
    for (uint32_t p = indexedPages(); p > firstCachedPage();) {
        offset -= lengths_[--p % kCacheCap];
        storePoint(p, offset);
    }
}

void PageIndex::addCheckpoint(uint32_t page, uint32_t offset) {
    if (page < kCacheCap) return;
    if (page == kCacheCap) {
        stride_ = checkpointStride(page + 1u);
        storeWindowPoints();
    }
    if (page & (stride_ / 2u - 1u)) return;
    if (page / stride_ == kCheckpoints) {
        // The odd checkpoints become exact midpoints at the new stride.
        for (uint32_t i = 0; i < kCheckpoints / 2; ++i) {
            points_[kCheckpoints + i] = points_[2 * i + 1];
            points_[i] = points_[2 * i];
        }
        stride_ *= 2;
    }
    storePoint(page, offset);
}

PageIndex::Cursor PageIndex::checkpointForPage(uint32_t page, uint32_t startOffset) const {
    const uint32_t available = checkpointPages();
    if (!stride_ || !available || page >= indexedPages()) return {0, startOffset};
    if (page >= available) page = available - 1u;
    const uint32_t slot = page / stride_;
    const uint32_t mid = slot * stride_ + stride_ / 2u;
    if (page >= mid && points_[kCheckpoints + slot]) return {mid, points_[kCheckpoints + slot]};
    return {slot * stride_, points_[slot]};
}

PageIndex::Cursor PageIndex::checkpointForOffset(uint32_t offset, uint32_t startOffset) const {
    const uint32_t available = checkpointPages();
    if (!stride_ || !available || offset <= startOffset) return {0, startOffset};
    // Start strictly before the requested offset so the replay can retain its predecessor.
    uint32_t lo = 0, hi = (available - 1u) / stride_ + 1u;
    while (hi - lo > 1u) {
        const uint32_t mid = lo + (hi - lo) / 2u;
        if (points_[mid] < offset) lo = mid;
        else hi = mid;
    }
    return {lo * stride_, points_[lo]};
}

bool PageIndex::loadCheckpoints(const Header& disk) {
    if (disk.indexedPages <= kCacheCap) return false;
    PageLengths lengths;
    auto* points = reinterpret_cast<uint8_t*>(points_);
    auto* spans = reinterpret_cast<uint8_t*>(lengths);
    if (vfs_->readAt(cachePath_, sizeof(Header), points, kPointBytes) != kPointBytes ||
        vfs_->readAt(cachePath_, sizeof(Header) + kPointBytes, spans, sizeof(lengths)) != sizeof(lengths) ||
        core::checksum32Update(core::checksum32(points, kPointBytes), spans, sizeof(lengths)) != disk.offsetsCrc)
        return false;

    uint32_t next = disk.nextOffset;
    const uint32_t first = disk.indexedPages - kCacheCap;
    const uint32_t stride = checkpointStride(disk.indexedPages);
    for (uint32_t i = kCacheCap; i; --i) {
        const auto bytes = lengths[i - 1];
        if (!bytes || bytes > kMaxPageBytes || bytes > next) return false;
        next -= bytes;
        const uint32_t page = first + i - 1u;
        if (!(page % stride) && points_[page / stride] != next) return false;
        lengths_[page % kCacheCap] = bytes;
    }
    const uint32_t used = (disk.indexedPages - 1u) / stride + 1u;
    if (points_[0] != header_.nextOffset || next < first) return false;
    for (uint32_t i = 0; i < used; ++i) {
        if (i && points_[i] <= points_[i - 1]) return false;
        if (i * stride < first && points_[i] >= next) return false;
    }
    std::memset(points_ + kCheckpoints, 0, kPointBytes);
    stride_ = stride;
    return true;
}

bool PageIndex::tryLoadFromVfs() {
    if (!vfs_ || !cachePath_[0]) return false;
    const core::VfsStat st = vfs_->stat(cachePath_);
    if (!st.exists || st.isDir) return false;

    auto discardCorrupt = [&]() {
        (void)vfs_->remove(cachePath_);
        return false;
    };

    if (st.size < sizeof(Header)) return discardCorrupt();

    Header disk{};
    if (vfs_->readAt(cachePath_, 0u, reinterpret_cast<uint8_t*>(&disk), sizeof(disk)) != sizeof(disk)) {
        return discardCorrupt();
    }
    if (std::memcmp(disk.magic, "RIDX", 4) != 0 || (disk.version != kOffsetVersion && disk.version != kFormatVersion)) {
        return discardCorrupt();
    }
    if (disk.headerCrc != computeHeaderCrc(disk)) {
        return discardCorrupt();
    }
    if (disk.fileSize != header_.fileSize ||
        disk.headHash != header_.headHash ||
        disk.tailHash != header_.tailHash ||
        disk.middleHash != header_.middleHash ||
        disk.layoutHash != header_.layoutHash) {
        // Stale cache for different content/layout/version: safely discard and rebuild.
        return discardCorrupt();
    }
    const bool complete = (disk.flags & kFlagComplete) != 0u;
    if (!disk.indexedPages || (disk.flags & ~kFlagComplete) ||
        disk.nextOffset > disk.fileSize || complete != (disk.nextOffset == disk.fileSize) ||
        disk.indexedPages - 1u > disk.nextOffset) return discardCorrupt();

    if (disk.version == kFormatVersion) {
        if (st.size != sizeof(Header) + kPointBytes + sizeof(PageLengths) || !loadCheckpoints(disk))
            return discardCorrupt();
        header_ = disk;
        loadedFromCache_ = true;
        return true;
    }
    // v4 stores up to 128 absolute offsets in logical order. Convert before
    // reusing the table for checkpoints, including on a legacy long book.
    const uint32_t first = disk.indexedPages > kCacheCap ? disk.indexedPages - kCacheCap : 0u;
    const uint32_t size = (disk.indexedPages - first) * sizeof(uint32_t);
    auto* data = reinterpret_cast<uint8_t*>(points_);
    if (st.size != sizeof(Header) + size || vfs_->readAt(cachePath_, sizeof(Header), data, size) != size ||
        disk.offsetsCrc != core::checksum32(data, size)) return discardCorrupt();
    uint32_t next = disk.nextOffset;
    for (uint32_t p = disk.indexedPages; p > first;) {
        --p;
        const uint32_t offset = points_[p - first];
        // Only an empty document (possibly just a BOM) can have a page at EOF.
        if (offset < first || offset > next || next - offset > kMaxPageBytes ||
            (offset == next && !(disk.indexedPages == 1u && complete && offset == header_.nextOffset)))
            return discardCorrupt();
        lengths_[p % kCacheCap] = static_cast<uint16_t>(next - offset);
        next = offset;
    }
    if (first) {
        stride_ = checkpointStride(disk.indexedPages);
        backfill_ = {0, header_.nextOffset};
    }
    header_ = disk;
    dirty_ = false;
    loadedFromCache_ = true;
    return true;
}

bool PageIndex::open(vfs::MountTable* vfs, const char* cachePath,
                     const BookIdentity& identity, uint32_t layoutHash, uint32_t startOffset) {
    close();
    if (cachePath && std::strlen(cachePath) >= sizeof(cachePath_)) return false;
    vfs_ = vfs;
    if (cachePath && cachePath[0]) {
        std::snprintf(cachePath_, sizeof(cachePath_), "%s", cachePath);
    }
    std::memcpy(header_.magic, "RIDX", 4);
    header_.version = kOffsetVersion;
    header_.fileSize = identity.fileSize;
    header_.headHash = identity.headHash;
    header_.tailHash = identity.tailHash;
    header_.middleHash = identity.middleHash;
    header_.layoutHash = layoutHash;
    header_.nextOffset = startOffset <= identity.fileSize ? startOffset : 0u;

    // Only a fully validated disk header replaces the empty window. Compute
    // checksums for publication in persist(), never for each in-memory step.
    if (tryLoadFromVfs()) return true;

    if (identity.fileSize == 0u) {
        header_.indexedPages = 1u;
        header_.flags = kFlagComplete;
        lengths_[0] = 0u;
    }
    return true;
}

void PageIndex::rewind(uint32_t startOffset) {
    stride_ = 0;
    backfill_ = {UINT32_MAX, 0};
    header_.flags = 0;
    header_.indexedPages = 0;
    header_.nextOffset = startOffset;
    dirty_ = false;
    loadedFromCache_ = false;
}

void PageIndex::close() {
    stride_ = 0;
    backfill_ = {UINT32_MAX, 0};
    vfs_ = nullptr;
    cachePath_[0] = '\0';
    header_ = {};
    dirty_ = false;
    loadedFromCache_ = false;
}

void PageIndex::recordReplay(uint32_t page, const PageLayout& layout) {
    if (layout.readError || !stride_ || page >= indexedPages()) return;
    if (!needsBackfill()) {
        // A reloaded v5 has only whole-stride points. Learn from canonical replay,
        // never from a displayed page that might start at a bookmark or percentage.
        if ((page & (stride_ - 1u)) == stride_ / 2u)
            points_[kCheckpoints + page / stride_] = layout.startOffset;
        return;
    }
    if (page != backfill_.page || (backfill_.offset && layout.startOffset != backfill_.offset)) return;
    storePoint(page, layout.startOffset);
    backfill_ = {page + 1u, layout.nextOffset};
    const uint32_t first = firstCachedPage();
    if (backfill_.page < first && !layout.reachedEof) return;
    if (backfill_.page != first || backfill_.offset != windowOffset(first)) {
        // Inconsistent pagination: rebuild instead of publishing mixed offsets.
        rewind(points_[0]);
        return;
    }
    storeWindowPoints();
    backfill_ = {UINT32_MAX, 0};
    dirty_ = true;
}

uint16_t PageIndex::stepIndex(const core::IReadStream& stream, const TextPaginator& paginator,
                              uint16_t maxPages) {
    if ((!needsBackfill() && isComplete()) || maxPages == 0u) return 0u;
    StreamWindow window(stream);
    uint16_t added = 0u;
    while (added < maxPages && needsBackfill()) {
        const auto layout = paginator.layoutPage(window, backfill_.offset);
        if (layout.readError || layout.nextOffset <= backfill_.offset) return added;
        recordReplay(backfill_.page, layout);
        ++added;
    }
    while (added < maxPages && !isComplete()) {
        const uint32_t pageStart = header_.nextOffset;
        const PageLayout layout = paginator.layoutPage(window, pageStart);
        if (layout.readError) break;

        if (layout.startOffset != pageStart) header_.nextOffset = layout.startOffset; // BOM
        const uint32_t before = indexedPages();
        appendPage(layout);
        if (indexedPages() == before) break;
        ++added;
    }
    return added;
}

void PageIndex::appendPage(const PageLayout& layout) {
    const uint32_t pageStart = header_.nextOffset;
    const uint32_t bytes = layout.nextOffset - pageStart;
    if (isComplete() || layout.readError || layout.startOffset != pageStart ||
        layout.nextOffset < pageStart || layout.nextOffset > header_.fileSize || bytes > kMaxPageBytes ||
        (!bytes && pageStart != header_.fileSize)) return;
    addCheckpoint(header_.indexedPages, pageStart);
    lengths_[header_.indexedPages % kCacheCap] = static_cast<uint16_t>(bytes);
    ++header_.indexedPages;
    header_.nextOffset = layout.nextOffset;
    dirty_ = true;

    if (layout.reachedEof || layout.nextOffset == header_.fileSize) {
        header_.flags |= kFlagComplete;
    }
}

bool PageIndex::ensureIndexedThrough(const core::IReadStream& stream, const TextPaginator& paginator,
                                     uint32_t targetPageIndex) {
    while (header_.indexedPages <= targetPageIndex && !isComplete()) {
        if (stepIndex(stream, paginator, 8u) == 0u) break;
    }
    return targetPageIndex < header_.indexedPages;
}

uint32_t PageIndex::locatePageByOffset(const core::IReadStream& stream, const TextPaginator& paginator,
                                       uint32_t byteOffset) {
    while (!isComplete() && header_.nextOffset <= byteOffset) {
        if (stepIndex(stream, paginator, 8u) == 0u) break;
    }
    return cachedPageByOffset(byteOffset);
}

uint32_t PageIndex::cachedPageByOffset(uint32_t byteOffset) const {
    const uint32_t first = firstCachedPage();
    uint32_t offset = header_.nextOffset;
    for (uint32_t p = indexedPages(); p > first;) {
        offset -= lengths_[--p % kCacheCap];
        if (offset <= byteOffset) return p;
    }
    return first;
}

bool PageIndex::getPageOffset(uint32_t pageIndex, uint32_t& outOffset) const {
    if (pageIndex >= header_.indexedPages || pageIndex < firstCachedPage()) return false;
    outOffset = windowOffset(pageIndex);
    return true;
}

// Retire the 256-byte length buffer before MountTable::rename allocates two
// normalized paths on the ESP8266 stack, including in LTO builds.
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
bool PageIndex::writeSnapshot(const char* temp) {
    PageLengths lengths;
    const auto* points = reinterpret_cast<const uint8_t*>(points_);
    const auto* spans = reinterpret_cast<const uint8_t*>(lengths);
    header_.version = stride_ ? kFormatVersion : kOffsetVersion;
    const uint32_t size = stride_ ? kPointBytes : indexedPages() * sizeof(uint32_t);
    if (stride_) {
        for (uint32_t i = 0; i < kCacheCap; ++i)
            lengths[i] = lengths_[(firstCachedPage() + i) % kCacheCap];
        const uint32_t used = (indexedPages() - 1u) / stride_ + 1u;
        std::memset(points_ + used, 0, (kCheckpoints - used) * sizeof(uint32_t));
        header_.offsetsCrc = core::checksum32Update(core::checksum32(points, size), spans, sizeof(lengths));
    } else {
        uint32_t next = header_.nextOffset;
        for (uint32_t i = indexedPages(); i; --i) {
            next -= lengths_[i - 1];
            points_[i - 1] = next;
        }
        header_.offsetsCrc = core::checksum32(points, size);
    }
    header_.headerCrc = computeHeaderCrc(header_);
    auto* w = vfs_->openWriteStream(temp);
    if (!w) return false;
    const bool wrote = w->write(reinterpret_cast<const uint8_t*>(&header_), sizeof(header_)) &&
        w->write(points, size) && (!stride_ || w->write(spans, sizeof(lengths)));
    if (!wrote || !w->commit()) {
        w->abort();
        return false;
    }
    return true;
}

bool PageIndex::persist() {
    if (!dirty_ || needsBackfill() || !vfs_ || !cachePath_[0] || !header_.indexedPages) return false;
    char temp[sizeof(cachePath_) + 4];
    std::snprintf(temp, sizeof(temp), "%s.tmp", cachePath_);
    if (!writeSnapshot(temp)) return false;
    if (!vfs_->rename(temp, cachePath_)) {
        (void)vfs_->remove(temp);
        return false;
    }
    dirty_ = false;
    return true;
}

}  // namespace reader
