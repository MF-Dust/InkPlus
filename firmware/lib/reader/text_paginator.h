#pragma once

#include <cstdint>
#include "font_renderer.h"
#include "text_decoder.h"

namespace reader {

struct LayoutConfig {
    static constexpr uint16_t kPaginatorAlgoVersion = 2u;

    uint16_t maxWidthPx = 272;   // 296 - 12*2
    uint8_t maxLines = 7;
    uint8_t lineStepPx = 14;
    uint8_t fontPixelSize = 12;  // Font size in px
    uint16_t viewportW = 296;    // Viewport width
    uint16_t viewportH = 128;    // Viewport height
    uint8_t marginX = 8;         // Horizontal page margin
    uint8_t marginTop = 18;      // Top margin (incl. SystemBar)
    uint8_t marginBottom = 16;   // Bottom margin (incl. footer)
    uint8_t paragraphGapPx = 0;  // Extra vertical gap after explicit hard breaks
    uint16_t maxHeightPx = 0;    // Optional vertical budget (0 = ignore, use maxLines only)
    bool portrait = false;       // Screen orientation
    bool kinsokuEnabled = true;  // Chinese punctuation line-start/end rules
    bool keepAsciiWords = true;  // Avoid splitting English words/numbers mid-token
    uint16_t algoVersion = kPaginatorAlgoVersion;

    uint32_t fontIdentity = 0;
    uint32_t hash() const;
};

struct LineSpan {
    uint16_t offsetInPage = 0;  // Source bytes relative to PageLayout::startOffset
    uint16_t byteLen : 14;      // Excludes trailing CR/LF
    uint16_t hardBreak : 1;     // Explicit newline or EOF
    uint16_t justify : 1;       // Soft wrap with space left at the layout width

    constexpr LineSpan() : byteLen(0), hardBreak(0), justify(0) {}
};
static_assert(sizeof(LineSpan) == 4, "Each page stores 24 in-memory spans");

struct PageLayout {
    static constexpr uint8_t kMaxLinesCap = 24;

    uint32_t startOffset = 0;
    uint32_t nextOffset = 0;
    uint8_t lineCount = 0;
    bool reachedEof = false;
    bool readError = false;
    bool decodeError = false;
    LineSpan lines[kMaxLinesCap]{};

    uint32_t lineStart(uint8_t i) const { return startOffset + lines[i].offsetInPage; }
};

// Streaming Unicode text paginator with fixed 256-byte read window (zero heap allocation).
class TextPaginator {
public:
    static constexpr uint16_t kMaxLineTokens = 80;
    static constexpr size_t kMaxLineBytes = 4u * kMaxLineTokens;

    static_assert(kMaxLineBytes <= 0x3FFFu, "LineSpan must fit a full line of four-byte scalars");
    static_assert(PageLayout::kMaxLinesCap * (kMaxLineBytes + 4u) <= UINT16_MAX,
                  "Page-relative offsets must fit even with UTF-16 CRLF on every line");

    TextPaginator(const gfx::FontRenderer& font, LayoutConfig cfg = {});

    void setEncoding(TextEncoding encoding) { encoding_ = encoding; }
    TextEncoding encoding() const { return encoding_; }
    uint32_t indexHash() const;

    void setConfig(LayoutConfig cfg) { cfg_ = cfg; }
    const LayoutConfig& config() const { return cfg_; }

    // Layout a single page starting at startOffset. Guarantees nextOffset > startOffset when not EOF.
    PageLayout layoutPage(const core::IReadStream& stream, uint32_t startOffset) const;
    PageLayout layoutPage(StreamWindow& win, uint32_t startOffset) const;
    void layoutInto(StreamWindow& win, uint32_t startOffset, PageLayout& page) const;

    static bool isForbiddenLineStart(uint32_t cp);
    static bool isForbiddenLineEnd(uint32_t cp);
    static bool isAsciiWordChar(uint32_t cp);

private:
    const gfx::FontRenderer& font_;
    LayoutConfig cfg_{};
    TextEncoding encoding_ = TextEncoding::kUtf8;
};

}  // namespace reader
