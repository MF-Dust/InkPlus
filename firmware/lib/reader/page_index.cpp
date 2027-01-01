#include "page_index.h"
#include "types.h"

#include <cstdio>
#include <cstring>

namespace reader {

namespace {

using PageLengths = uint16_t[PageIndex::kCacheCap];
constexpr uint32_t kMaxPageBytes = PageLayout::kMaxLinesCap * (TextPaginator::kMaxLineBytes + 4u);
static_assert(kMaxPageBytes <= UINT16_MAX);
static_assert(sizeof(PageLengths) + sizeof(uint32_t) * PageIndex::kCheckpoints == 512u);

uint32_t checkpointStride(uint32_t pages) {
    uint32_t stride = 4;
    while ((pages - 1u) / stride >= PageIndex::kCheckpoints) stride *= 2;
    return stride;
}

// The v4 payload is in logical order. Split the ring at its oldest entry
// so even an aborted write leaves the live offsets untouched.
struct OffsetWindow {
    OffsetWindow(uint32_t* offsets, uint32_t pages)
        : count(pages < PageIndex::kCacheCap ? pages : PageIndex::kCacheCap),
          start((pages - count) % PageIndex::kCacheCap),
          tail(reinterpret_cast<uint8_t*>(offsets + start)),
          head(reinterpret_cast<uint8_t*>(offsets)) {}

    uint32_t tailBytes() const { return (count - start) * sizeof(uint32_t); }
    uint32_t headBytes() const { return start * sizeof(uint32_t); }
    uint32_t checksum() const {
        return core::checksum32Update(core::checksum32(tail, tailBytes()), head, headBytes());
    }

    const uint32_t count;
    const uint32_t start;
    uint8_t* const tail;
    uint8_t* const head;
};

}  // namespace

uint32_t PageIndex::computeHeaderCrc(const Header& h) {
    return core::checksum32(reinterpret_cast<const uint8_t*>(&h), offsetof(Header, headerCrc));
}

void PageIndex::addCheckpoint(uint32_t page, uint32_t offset) {
    if (page == kCacheCap) {
        stride_ = checkpointStride(page + 1u);
        for (uint32_t i = 0; i < kCacheCap / stride_; ++i)
            checkpoints_[i] = offsets_[i * stride_];
    }
    if (!stride_ || (page & (stride_ - 1u))) return;
    if (page / stride_ == kCheckpoints) {
        for (uint32_t i = 0; i < kCheckpoints / 2; ++i)
            checkpoints_[i] = checkpoints_[2 * i];
        stride_ *= 2;
    }
    checkpoints_[page / stride_] = offset;
}

PageIndex::Cursor PageIndex::checkpointForPage(uint32_t page, uint32_t startOffset) const {
    const uint32_t available = checkpointPages();
    if (!stride_ || !available || page >= indexedPages()) return {0, startOffset};
    if (page >= available) page = available - 1u;
    const uint32_t slot = page / stride_;
    return {slot * stride_, checkpoints_[slot]};
}

PageIndex::Cursor PageIndex::checkpointForOffset(uint32_t offset, uint32_t startOffset) const {
    const uint32_t available = checkpointPages();
    if (!stride_ || !available || offset <= startOffset) return {0, startOffset};
    // Start strictly before the requested offset so the replay can retain its predecessor.
    uint32_t lo = 0, hi = (available - 1u) / stride_ + 1u;
    while (hi - lo > 1u) {
        const uint32_t mid = lo + (hi - lo) / 2u;
        if (checkpoints_[mid] < offset) lo = mid;
        else hi = mid;
    }
    return {lo * stride_, checkpoints_[lo]};
}

bool PageIndex::loadCheckpoints(const Header& disk) {
    if (disk.indexedPages <= kCacheCap) return false;
    PageLengths lengths;
    auto* points = reinterpret_cast<uint8_t*>(checkpoints_);
    auto* spans = reinterpret_cast<uint8_t*>(lengths);
    if (vfs_->readAt(cachePath_, sizeof(Header), points, sizeof(checkpoints_)) != sizeof(checkpoints_) ||
        vfs_->readAt(cachePath_, sizeof(Header) + sizeof(checkpoints_), spans, sizeof(lengths)) != sizeof(lengths) ||
        core::checksum32Update(core::checksum32(points, sizeof(checkpoints_)), spans, sizeof(lengths)) != disk.offsetsCrc)
        return false;

    uint32_t next = disk.nextOffset;
    const uint32_t first = disk.indexedPages - kCacheCap;
    for (uint32_t i = kCacheCap; i; --i) {
        const auto bytes = lengths[i - 1];
        if (!bytes || bytes > kMaxPageBytes || bytes > next) return false;
        next -= bytes;
        offsets_[(first + i - 1u) % kCacheCap] = next;
    }
    const uint32_t stride = checkpointStride(disk.indexedPages);
    const uint32_t used = (disk.indexedPages - 1u) / stride + 1u;
    if (checkpoints_[0] != header_.nextOffset || next < first) return false;
    for (uint32_t i = 0; i < used; ++i) {
        const uint32_t page = i * stride;
        if (i && checkpoints_[i] <= checkpoints_[i - 1]) return false;
        if (page < first ? checkpoints_[i] >= next : checkpoints_[i] != offsets_[page % kCacheCap])
            return false;
    }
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
        if (st.size != sizeof(Header) + sizeof(checkpoints_) + sizeof(PageLengths) || !loadCheckpoints(disk))
            return discardCorrupt();
        header_ = disk;
        loadedFromCache_ = true;
        return true;
    }
    const OffsetWindow window(offsets_, disk.indexedPages);
    const uint32_t split = sizeof(Header) + window.tailBytes();
    if (st.size != split + window.headBytes() ||
        vfs_->readAt(cachePath_, sizeof(Header), window.tail, window.tailBytes()) != window.tailBytes() ||
        (window.headBytes() &&
         vfs_->readAt(cachePath_, split, window.head, window.headBytes()) != window.headBytes()) ||
        disk.offsetsCrc != window.checksum()) return discardCorrupt();

    uint32_t previous = 0;
    for (uint32_t i = 0; i < window.count; ++i) {
        const uint32_t offset = offsets_[(window.start + i) % kCacheCap];
        if (offset < disk.indexedPages - window.count || (i && offset <= previous))
            return discardCorrupt();
        previous = offset;
    }
    // Only an empty document (possibly just a BOM) can have a page at EOF.
    if (previous >= disk.nextOffset &&
        !(disk.indexedPages == 1u && complete && previous == disk.fileSize &&
          previous == header_.nextOffset)) return discardCorrupt();
    if (disk.indexedPages > kCacheCap) {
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
        offsets_[0] = 0u;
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
    if (!needsBackfill() || page != backfill_.page || layout.readError ||
        (backfill_.offset && layout.startOffset != backfill_.offset)) return;
    if (page % stride_ == 0) checkpoints_[page / stride_] = layout.startOffset;
    backfill_ = {page + 1u, layout.nextOffset};
    const uint32_t first = firstCachedPage();
    if (backfill_.page < first && !layout.reachedEof) return;
    if (backfill_.page != first || backfill_.offset != offsets_[first % kCacheCap]) {
        // Inconsistent pagination: rebuild instead of publishing mixed offsets.
        rewind(checkpoints_[0]);
        return;
    }
    const uint32_t used = (indexedPages() - 1u) / stride_ + 1u;
    const uint32_t firstSlot = (first - 1u) / stride_ + 1u;
    for (uint32_t i = firstSlot; i < used; ++i)
        checkpoints_[i] = offsets_[(i * stride_) % kCacheCap];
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
        appendPage(layout);
        ++added;
    }
    return added;
}

void PageIndex::appendPage(const PageLayout& layout) {
    const uint32_t pageStart = header_.nextOffset;
    if (isComplete() || layout.readError || layout.startOffset != pageStart) return;
    addCheckpoint(header_.indexedPages, pageStart);
    offsets_[header_.indexedPages % kCacheCap] = pageStart;
    ++header_.indexedPages;
    header_.nextOffset = layout.nextOffset;
    dirty_ = true;

    if (layout.reachedEof || layout.nextOffset >= header_.fileSize || layout.nextOffset <= pageStart) {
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
    if (header_.indexedPages == 0u) return 0u;
    // Page numbers remain sorted by source offset across physical wraparound.
    uint32_t lo = firstCachedPage();
    uint32_t hi = header_.indexedPages;
    while (hi - lo > 1u) {
        const uint32_t mid = lo + (hi - lo) / 2u;
        if (offsets_[mid % kCacheCap] <= byteOffset) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return lo;
}

bool PageIndex::getPageOffset(uint32_t pageIndex, uint32_t& outOffset) const {
    if (pageIndex >= header_.indexedPages || pageIndex < firstCachedPage()) return false;
    outOffset = offsets_[pageIndex % kCacheCap];
    return true;
}

// Retire the 256-byte length buffer before MountTable::rename allocates two
// normalized paths on the ESP8266 stack, including in LTO builds.
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
bool PageIndex::writeSnapshot(const char* temp) {
    const OffsetWindow window(offsets_, header_.indexedPages);
    PageLengths lengths;
    const auto* points = reinterpret_cast<const uint8_t*>(checkpoints_);
    const auto* spans = reinterpret_cast<const uint8_t*>(lengths);
    header_.version = stride_ ? kFormatVersion : kOffsetVersion;
    if (stride_) {
        uint32_t next = header_.nextOffset;
        for (uint32_t i = kCacheCap; i; --i) {
            const uint32_t offset = offsets_[(window.start + i - 1u) % kCacheCap];
            if (offset >= next || next - offset > kMaxPageBytes) return false;
            lengths[i - 1] = static_cast<uint16_t>(next - offset);
            next = offset;
        }
        const uint32_t used = (indexedPages() - 1u) / stride_ + 1u;
        std::memset(checkpoints_ + used, 0, (kCheckpoints - used) * sizeof(uint32_t));
        header_.offsetsCrc = core::checksum32Update(core::checksum32(points, sizeof(checkpoints_)), spans, sizeof(lengths));
    } else {
        header_.offsetsCrc = window.checksum();
    }
    header_.headerCrc = computeHeaderCrc(header_);
    auto* w = vfs_->openWriteStream(temp);
    if (!w) return false;
    const bool wrote = w->write(reinterpret_cast<const uint8_t*>(&header_), sizeof(header_)) &&
        (stride_ ? w->write(points, sizeof(checkpoints_)) && w->write(spans, sizeof(lengths))
                 : w->write(window.tail, window.tailBytes()) &&
                   (!window.headBytes() || w->write(window.head, window.headBytes())));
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
