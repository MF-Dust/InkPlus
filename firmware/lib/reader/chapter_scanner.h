#pragma once

#include <cstdint>
#include "text_encoding.h"

namespace reader {

struct ChapterEntry {
    uint32_t byteOffset = 0;
    char title[48] = {0};
};

// Streaming chapter/TOC detector (zero heap allocation, supports Chinese & English headings).
class ChapterScanner {
public:
    static constexpr uint16_t kMaxChapters = 64;
    static constexpr uint8_t kMaxPrevWindows = 6;

    void reset(TextEncoding encoding = TextEncoding::kUtf8);
    void resetFrom(TextEncoding encoding, uint32_t startOffset, bool skipPartialLine = false);

    // Advance/retreat the 64-chapter window without growing WorkArena.
    bool loadNextWindow(TextEncoding encoding, uint32_t fileSize);
    bool loadPrevWindow(TextEncoding encoding);
    bool jumpWindowTo(TextEncoding encoding, uint32_t targetOffset);

    // Automatic navigation keeps the current and preceding headings across a
    // window boundary. Manual next/previous groups retain their original size.
    bool follow(uint32_t offset, uint32_t fileSize, int direction);
    bool startNear(uint32_t offset);
    uint32_t scannedThrough() const {
        return !complete_ && lineLen_ && !lineTruncated_ ? lineStart_ : cursor_;
    }

    // Scan a byte budget, finishing the final scalar or CRLF (up to 3 extra bytes).
    // Preserves partial lines across calls so chunk boundaries never split or fabricate headings.
    // Returns true when scan has reached EOF or kMaxChapters.
    bool scanStep(const core::IReadStream& stream, uint32_t maxBytes = 16384);

    // Convenience full scan (suitable for small/medium books or tests).
    void scanAll(const core::IReadStream& stream, TextEncoding encoding = TextEncoding::kUtf8);

    uint16_t count() const { return count_; }
    uint32_t startOffset() const { return startOffset_; }
    uint32_t cursor() const { return cursor_; }
    bool isComplete() const { return complete_; }
    bool hasMoreAfter(uint32_t fileSize) const { return count_ == kMaxChapters && cursor_ < fileSize; }
    bool hasPrevWindow() const { return startOffset_ > 0u; }
    const ChapterEntry& entry(uint16_t idx) const { return entries_[idx]; }

    static bool isChapterHeading(const char* line, size_t len);

private:
    void flushCurrentLine();
    void pushPrevStart(uint32_t offset);

    ChapterEntry entries_[kMaxChapters]{};
    uint32_t prevStarts_[kMaxPrevWindows]{};
    uint32_t startOffset_ = 0;
    uint32_t cursor_ = 0;
    uint32_t lineStart_ = 0;
    uint16_t count_ = 0;
    uint8_t prevCount_ = 0;
    bool complete_ = false;
    bool lineTruncated_ = false;
    bool skipPartialLine_ = false;
    TextEncoding encoding_ = TextEncoding::kUtf8;

    // Persistent line state across incremental scanStep() calls
    char lineBuf_[128]{};
    size_t lineLen_ = 0;
};

}  // namespace reader
