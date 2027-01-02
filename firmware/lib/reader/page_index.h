#pragma once

#include <cstdint>
#include "book_state.h"
#include "mount_table.h"
#include "text_paginator.h"

namespace reader {

// Rebuildable page start-offset cache stored under /var/cache/idx/ (GLOSSARY: PageIndex, ADR-0017).
// Zero heap allocation; invalidated on any file identity, font, layout, viewport, orientation,
// pagination algorithm, or index format version change. Corrupt indexes are discarded safely
// without affecting durable BookState.
class PageIndex {
public:
    static constexpr uint16_t kOffsetVersion = 4u;
    static constexpr uint16_t kFormatVersion = 5u;
    static constexpr uint32_t kFlagComplete = 1u;
    static constexpr uint32_t kCacheCap = 128u;
    static constexpr uint32_t kCheckpoints = 64u;
    struct Cursor {
        uint32_t page;
        uint32_t offset;
    };

#pragma pack(push, 1)
    struct Header {
        char magic[4];        // "RIDX"
        uint16_t version;     // v4 offsets or v5 checkpoints and lengths
        uint16_t flags;       // kFlagComplete
        uint32_t fileSize;
        uint32_t headHash;
        uint32_t tailHash;
        uint32_t middleHash;
        uint32_t offsetsCrc;
        uint32_t layoutHash;
        uint32_t indexedPages;
        uint32_t nextOffset;
        uint32_t headerCrc;
    };
#pragma pack(pop)

    bool open(vfs::MountTable* vfs, const char* cachePath,
              const BookIdentity& identity, uint32_t layoutHash, uint32_t startOffset = 0u);
    void close();
    void rewind(uint32_t startOffset);
    bool beforeWindow(uint32_t offset) const {
        const uint32_t first = firstCachedPage();
        return first != 0 && offset < windowOffset(first);
    }

    uint16_t stepIndex(const core::IReadStream& stream, const TextPaginator& paginator,
                       uint16_t maxPages = 8u);
    void appendPage(const PageLayout& layout);
    // A legacy long book may already have a total but lack the v5 checkpoints.
    bool needsBackfill() const { return backfill_.page != UINT32_MAX; }
    void recordReplay(uint32_t page, const PageLayout& layout);
    uint32_t nextOffset() const { return header_.nextOffset; }
    bool ensureIndexedThrough(const core::IReadStream& stream, const TextPaginator& paginator,
                              uint32_t targetPageIndex);
    uint32_t locatePageByOffset(const core::IReadStream& stream, const TextPaginator& paginator,
                                uint32_t byteOffset);

    // In-memory search only. Caller checks beforeWindow() and nextOffset() first.
    uint32_t cachedPageByOffset(uint32_t byteOffset) const;
    bool getPageOffset(uint32_t pageIndex, uint32_t& outOffset) const;

    // Pick a safe starting point for replay outside the exact window.
    Cursor checkpointForPage(uint32_t page, uint32_t startOffset) const;
    Cursor checkpointForOffset(uint32_t offset, uint32_t startOffset) const;
    uint32_t indexedPages() const { return header_.indexedPages; }
    bool isComplete() const { return (header_.flags & kFlagComplete) != 0u; }
    uint32_t fileSize() const { return header_.fileSize; }
    uint32_t layoutHash() const { return header_.layoutHash; }
    bool loadedFromCache() const { return loadedFromCache_; }
    bool persist();

private:
    uint32_t firstCachedPage() const {
        return header_.indexedPages > kCacheCap ? header_.indexedPages - kCacheCap : 0u;
    }
    uint32_t checkpointPages() const { return needsBackfill() ? backfill_.page : indexedPages(); }
    static uint32_t computeHeaderCrc(const Header& h);
    bool tryLoadFromVfs();
    bool loadCheckpoints(const Header& disk);
    bool writeSnapshot(const char* temp);
    uint32_t windowOffset(uint32_t page) const;
    void storePoint(uint32_t page, uint32_t offset);
    void storeWindowPoints();
    void addCheckpoint(uint32_t page, uint32_t offset);

    vfs::MountTable* vfs_ = nullptr;
    char cachePath_[64]{};
    Header header_{};
    uint16_t lengths_[kCacheCap]{};  // Logical page p lives at p % kCacheCap.
    // First half: v5 checkpoints. Second half: volatile midpoints (zero if unknown).
    // Before the first wrap the same storage stages v4 absolute offsets.
    static_assert(kCacheCap == 2 * kCheckpoints);
    uint32_t points_[kCacheCap]{};
    uint32_t stride_ = 0;  // Zero until the first wrap.
    Cursor backfill_{UINT32_MAX, 0};
    bool dirty_ = false;
    bool loadedFromCache_ = false;
};

}  // namespace reader
