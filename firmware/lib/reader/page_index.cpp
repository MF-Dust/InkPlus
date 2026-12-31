#include "page_index.h"
#include "types.h"

#include <cstdio>
#include <cstring>

namespace reader {

uint32_t PageIndex::computeHeaderCrc(const Header& h) {
    return core::checksum32(reinterpret_cast<const uint8_t*>(&h), offsetof(Header, headerCrc));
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
    if (std::memcmp(disk.magic, "RIDX", 4) != 0 || disk.version != kFormatVersion) {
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
    // persist() only publishes a single contiguous window. Bound before multiplying.
    if (!disk.indexedPages || disk.indexedPages > kCacheCap || disk.nextOffset > disk.fileSize)
        return discardCorrupt();
    const uint32_t expectedBytes = sizeof(Header) + disk.indexedPages * sizeof(uint32_t);
    if (st.size != expectedBytes) {
        return discardCorrupt();
    }

    const uint32_t count = disk.indexedPages;
    if (vfs_->readAt(cachePath_, sizeof(Header), reinterpret_cast<uint8_t*>(offsets_),
                     count * sizeof(uint32_t)) != count * sizeof(uint32_t)) {
        return discardCorrupt();
    }
    if (disk.offsetsCrc != core::checksum32(reinterpret_cast<const uint8_t*>(offsets_),
                                             count * sizeof(uint32_t))) return discardCorrupt();
    for (uint32_t i = 0; i < count; ++i) {
        if (offsets_[i] > disk.fileSize || (i && offsets_[i] <= offsets_[i - 1u]))
            return discardCorrupt();
    }
    header_ = disk;
    dirty_ = false;
    loadedFromCache_ = true;
    return true;
}

bool PageIndex::open(vfs::MountTable* vfs, const char* cachePath,
                     const BookIdentity& identity, uint32_t layoutHash, uint32_t startOffset) {
    close();
    vfs_ = vfs;
    if (cachePath && cachePath[0]) {
        std::snprintf(cachePath_, sizeof(cachePath_), "%s", cachePath);
    }
    std::memcpy(header_.magic, "RIDX", 4);
    header_.version = kFormatVersion;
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
    header_.flags = 0;
    header_.indexedPages = 0;
    header_.nextOffset = startOffset;
    dirty_ = false;
    loadedFromCache_ = false;
}

void PageIndex::close() {
    vfs_ = nullptr;
    cachePath_[0] = '\0';
    header_ = {};
    dirty_ = false;
    loadedFromCache_ = false;
}

uint16_t PageIndex::stepIndex(const core::IReadStream& stream, const TextPaginator& paginator,
                              uint16_t maxPages) {
    if (isComplete() || maxPages == 0u) return 0u;
    uint16_t added = 0u;
    while (added < maxPages && !isComplete()) {
        const uint32_t pageStart = header_.nextOffset;
        const PageLayout layout = paginator.layoutPage(stream, pageStart);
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

bool PageIndex::persist() {
    if (!dirty_ || !vfs_ || !cachePath_[0]) return false;
    // Only persist contiguous indexes starting from page 0 that fit in our RAM window.
    if (header_.indexedPages > kCacheCap || header_.indexedPages == 0u) return false;
    core::IStreamWriter* w = vfs_->openWriteStream(cachePath_);
    if (!w) return false;
    header_.offsetsCrc = core::checksum32(reinterpret_cast<const uint8_t*>(offsets_),
                                          header_.indexedPages * sizeof(uint32_t));
    header_.headerCrc = computeHeaderCrc(header_);
    const bool ok = w->write(reinterpret_cast<const uint8_t*>(&header_), sizeof(header_)) &&
                    w->write(reinterpret_cast<const uint8_t*>(offsets_),
                             header_.indexedPages * sizeof(uint32_t)) &&
                    w->commit();
    if (!ok) {
        w->abort();
        return false;
    }
    dirty_ = false;
    return true;
}

}  // namespace reader
