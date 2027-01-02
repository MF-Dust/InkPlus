#include "chapter_scanner.h"

#include <algorithm>
#include <cstring>
#include "progmem.h"
#include "text_decoder.h"

namespace reader {

namespace {

size_t pgmStrLen(const char* p) {
    size_t n = 0;
    while (INKSLIP_PGM_READ_U8(p + n) != 0) ++n;
    return n;
}

bool matchMemP(const char* s, const char* pgmTok, size_t tlen) {
    for (size_t i = 0; i < tlen; ++i) {
        if (static_cast<uint8_t>(s[i]) != INKSLIP_PGM_READ_U8(pgmTok + i)) {
            return false;
        }
    }
    return true;
}

bool startsWithP(const char* s, size_t len, const char* pgmPrefix) {
    const size_t plen = pgmStrLen(pgmPrefix);
    return len >= plen && matchMemP(s, pgmPrefix, plen);
}

bool endsWithP(const char* s, size_t len, const char* pgmSuffix) {
    const size_t slen = pgmStrLen(pgmSuffix);
    return len >= slen && matchMemP(s + len - slen, pgmSuffix, slen);
}

bool containsTokenP(const char* s, size_t len, const char* pgmTok, size_t tlen) {
    if (tlen == 0 || tlen > len) return false;
    for (size_t i = 0; i + tlen <= len; ++i) {
        if (matchMemP(s + i, pgmTok, tlen)) {
            return true;
        }
    }
    return false;
}

// Check if [s, s+len) contains any token from a double-NUL-terminated PROGMEM token list.
// maxCount == 0 checks all entries.
bool containsAnyP(const char* s, size_t len, const char* pgmList, size_t maxCount = 0) {
    const char* p = pgmList;
    size_t idx = 0;
    while (INKSLIP_PGM_READ_U8(p) != 0) {
        if (maxCount > 0 && idx >= maxCount) break;
        const size_t tlen = pgmStrLen(p);
        if (containsTokenP(s, len, p, tlen)) return true;
        p += tlen + 1;
        ++idx;
    }
    return false;
}

// Double-NUL-terminated PROGMEM heading token tables (zero DRAM footprint on ESP8266).
static const char kUnitTokensP[] INKSLIP_PROGMEM =
    "\xE7\xAB\xA0\0"  // 章
    "\xE8\x8A\x82\0"  // 节
    "\xE5\x9B\x9E\0"  // 回
    "\xE5\x8D\xB7\0"  // 卷
    "\xE7\xAF\x87\0"  // 篇
    "\xE9\x83\xA8\0"  // 部
    "\xE9\x9B\x86\0"  // 集 (index 6; inner bracket match uses first 6)
    "\0";

static const char kSpecialPrefixesP[] INKSLIP_PROGMEM =
    "\xE5\xBA\x8F\xE7\xAB\xA0\0"  // 序章
    "\xE5\xBA\x8F\xE8\xA8\x80\0"  // 序言
    "\xE5\x89\x8D\xE8\xA8\x80\0"  // 前言
    "\xE5\xBC\x95\xE5\xAD\x90\0"  // 引子
    "\xE6\xA5\x94\xE5\xAD\x90\0"  // 楔子
    "\xE7\x95\xAA\xE5\xA4\x96\0"  // 番外
    "\xE5\x90\x8E\xE8\xAE\xB0\0"  // 后记
    "\xE5\xB0\xBE\xE5\xA3\xB0\0"  // 尾声
    "\xE8\xA1\xA5\xE8\xAE\xB0\0"  // 补记
    "\xE7\xBB\x88\xE7\xAB\xA0\0"  // 终章
    "\xE9\x99\x84\xE5\xBD\x95\0"  // 附录
    "\0";

static const char kExactPartsP[] INKSLIP_PROGMEM =
    "\xE4\xB8\x8A\xE9\x83\xA8\0"  // 上部
    "\xE4\xB8\xAD\xE9\x83\xA8\0"  // 中部
    "\xE4\xB8\x8B\xE9\x83\xA8\0"  // 下部
    "\xE4\xB8\x8A\xE7\xAF\x87\0"  // 上篇
    "\xE4\xB8\xAD\xE7\xAF\x87\0"  // 中篇
    "\xE4\xB8\x8B\xE7\xAF\x87\0"  // 下篇
    "\xE4\xB8\x8A\xE5\x8D\xB7\0"  // 上卷
    "\xE4\xB8\xAD\xE5\x8D\xB7\0"  // 中卷
    "\xE4\xB8\x8B\xE5\x8D\xB7\0"  // 下卷
    "\0";

static const char kDialogueRejectsP[] INKSLIP_PROGMEM =
    "\xE2\x80\xA6\0"  // …
    "\xE3\x80\x82\0"  // 。
    "\xEF\xBC\x9F\0"  // ？
    "\xEF\xBC\x81\0"  // ！
    "\0";

static const char kSceneTokensP[] INKSLIP_PROGMEM =
    "\xE5\xB9\xB4\0"              // 年
    "\xE7\xBA\xAA\xE5\x85\x83\0"  // 纪元
    "\xE6\x97\xB6\xE9\x97\xB4\0"  // 时间
    "\xE6\x9C\xAB\xE6\x97\xA5\0"  // 末日
    "\0";

void trimSpaces(const char*& line, size_t& len) {
    // Trim leading ASCII spaces/tabs and UTF-8 full-width space (E3 80 80)
    while (len > 0) {
        if (line[0] == ' ' || line[0] == '\t') {
            ++line;
            --len;
        } else if (len >= 3 &&
                   static_cast<uint8_t>(line[0]) == 0xE3u &&
                   static_cast<uint8_t>(line[1]) == 0x80u &&
                   static_cast<uint8_t>(line[2]) == 0x80u) {
            line += 3;
            len -= 3;
        } else {
            break;
        }
    }
    // Trim trailing ASCII spaces/tabs and UTF-8 full-width space
    while (len > 0) {
        if (line[len - 1] == ' ' || line[len - 1] == '\t') {
            --len;
        } else if (len >= 3 &&
                   static_cast<uint8_t>(line[len - 3]) == 0xE3u &&
                   static_cast<uint8_t>(line[len - 2]) == 0x80u &&
                   static_cast<uint8_t>(line[len - 1]) == 0x80u) {
            len -= 3;
        } else {
            break;
        }
    }
}

// Safely copy UTF-8 bytes into dst without splitting a multi-byte character.
// When truncated, appends "..." so callers and UI always indicate long titles cleanly.
void copyUtf8Ellipsis(char* dst, size_t dstCap, const char* src, size_t srcLen) {
    if (!dst || dstCap == 0) return;
    if (srcLen <= dstCap - 1) {
        std::memcpy(dst, src, srcLen);
        dst[srcLen] = '\0';
        return;
    }
    if (dstCap <= 4) {
        size_t n = dstCap - 1;
        while (n > 0 && (static_cast<uint8_t>(src[n]) & 0xC0u) == 0x80u) {
            --n;
        }
        std::memcpy(dst, src, n);
        dst[n] = '\0';
        return;
    }
    size_t n = dstCap - 4;  // Reserve 3 bytes for "..." + 1 byte for NUL
    // Walk back past any incomplete trailing UTF-8 multi-byte sequence
    while (n > 0 && (static_cast<uint8_t>(src[n]) & 0xC0u) == 0x80u) {
        --n;
    }
    // Trim trailing spaces or dots right before "..." to avoid " ..." or "...."
    while (n > 0 && (src[n - 1] == ' ' || src[n - 1] == '\t' || src[n - 1] == '.')) {
        --n;
    }
    std::memcpy(dst, src, n);
    dst[n] = '.';
    dst[n + 1] = '.';
    dst[n + 2] = '.';
    dst[n + 3] = '\0';
}

bool isValidHeadingBoundary(const char* rest, size_t restLen) {
    if (restLen == 0) return true;
    if (rest[0] == ' ' || rest[0] == '\t' || rest[0] == ':' || rest[0] == '-') return true;
    // Full-width space (E3 80 80), full-width colon (EF BC 9A), em-dash (E2 80 94), "之" (E4 B9 8B)
    return startsWithP(rest, restLen, INKSLIP_PSTR("\xE3\x80\x80")) ||
           startsWithP(rest, restLen, INKSLIP_PSTR("\xEF\xBC\x9A")) ||
           startsWithP(rest, restLen, INKSLIP_PSTR("\xE2\x80\x94")) ||
           startsWithP(rest, restLen, INKSLIP_PSTR("\xE4\xB9\x8B"));
}

bool isChapterHeadingTrimmed(const char* line, size_t len) {
    if (len < 2 || len > 96) {
        return false;
    }

    // English: "Chapter ", "CHAPTER ", "Part ", "PART ", "Prologue", "Epilogue"
    if (startsWithP(line, len, INKSLIP_PSTR("Chapter ")) ||
        startsWithP(line, len, INKSLIP_PSTR("CHAPTER ")) ||
        startsWithP(line, len, INKSLIP_PSTR("Part ")) ||
        startsWithP(line, len, INKSLIP_PSTR("PART "))) {
        return true;
    }
    if (startsWithP(line, len, INKSLIP_PSTR("Prologue")) && isValidHeadingBoundary(line + 8, len - 8)) {
        return true;
    }
    if (startsWithP(line, len, INKSLIP_PSTR("Epilogue")) && isValidHeadingBoundary(line + 8, len - 8)) {
        return true;
    }

    // Chinese: starts with "第" (E7 AC AC) and contains 章/节/回/卷/篇/部/集 within first 36 bytes
    if (startsWithP(line, len, INKSLIP_PSTR("\xE7\xAC\xAC"))) {
        const size_t searchLen = std::min<size_t>(len, 36);
        if (containsAnyP(line + 3, searchLen - 3, kUnitTokensP)) {
            return true;
        }
    }

    // Special Chinese structural headings (exact match or followed by heading separator, not narrative sentence)
    if (!endsWithP(line, len, INKSLIP_PSTR("\xE3\x80\x82"))) {  // Exclude lines ending with '。'
        for (const char* p = kSpecialPrefixesP; INKSLIP_PGM_READ_U8(p) != 0;) {
            const size_t plen = pgmStrLen(p);
            if (len >= plen && matchMemP(line, p, plen) &&
                isValidHeadingBoundary(line + plen, len - plen)) {
                return true;
            }
            p += plen + 1;
        }

        // Exact standalone part headings: 上部/中部/下部/上篇/中篇/下篇/上卷/中卷/下卷
        for (const char* p = kExactPartsP; INKSLIP_PGM_READ_U8(p) != 0;) {
            const size_t plen = pgmStrLen(p);
            if (len == plen && matchMemP(line, p, plen)) {
                return true;
            }
            p += plen + 1;
        }
    }

    // Bracketed scene/era headings: "【...】" containing time/era/chapter markers (avoiding dialogue in 【】)
    if (len >= 12 &&
        startsWithP(line, len, INKSLIP_PSTR("\xE3\x80\x90")) &&  // 【
        endsWithP(line, len, INKSLIP_PSTR("\xE3\x80\x91"))) {    // 】
        const char* inner = line + 3;
        const size_t innerLen = len - 6;
        if (!containsAnyP(inner, innerLen, kDialogueRejectsP)) {
            if (containsAnyP(inner, innerLen, kSceneTokensP)) {
                return true;
            }
            if (startsWithP(inner, innerLen, INKSLIP_PSTR("\xE7\xAC\xAC")) &&
                containsAnyP(inner + 3, std::min<size_t>(innerLen - 3, 33), kUnitTokensP, 6)) {
                return true;
            }
        }
    }

    return false;
}

}  // namespace

void ChapterScanner::reset(TextEncoding encoding) {
    prevCount_ = 0;
    resetFrom(encoding, 0u, false);
}

void ChapterScanner::resetFrom(TextEncoding encoding, uint32_t startOffset, bool skipPartialLine) {
    encoding_ = encoding;
    startOffset_ = startOffset;
    count_ = 0;
    cursor_ = startOffset;
    complete_ = false;
    lineLen_ = 0;
    lineStart_ = startOffset;
    lineTruncated_ = false;
    skipPartialLine_ = skipPartialLine;
}

void ChapterScanner::pushPrevStart(uint32_t offset) {
    if (prevCount_ < kMaxPrevWindows) {
        prevStarts_[prevCount_++] = offset;
    } else {
        for (uint8_t i = 1u; i < kMaxPrevWindows; ++i) {
            prevStarts_[i - 1u] = prevStarts_[i];
        }
        prevStarts_[kMaxPrevWindows - 1u] = offset;
    }
}

bool ChapterScanner::loadNextWindow(TextEncoding encoding, uint32_t fileSize) {
    if (!hasMoreAfter(fileSize)) return false;
    pushPrevStart(startOffset_);
    resetFrom(encoding, cursor_, false);
    return true;
}

bool ChapterScanner::loadPrevWindow(TextEncoding encoding) {
    if (!hasPrevWindow()) return false;
    const uint32_t target = prevCount_ > 0u ? prevStarts_[--prevCount_] : 0u;
    resetFrom(encoding, target, false);
    return true;
}

bool ChapterScanner::jumpWindowTo(TextEncoding encoding, uint32_t targetOffset) {
    if (targetOffset == startOffset_) return false;
    if (targetOffset == 0u) {
        reset(encoding);
        return true;
    }
    const uint32_t back = isUtf16(encoding) ? 2u : 1u;
    const uint32_t aligned = targetOffset - targetOffset % back;
    const uint32_t probe = aligned >= back ? aligned - back : 0u;
    // A backward jump may bypass several saved groups. Retain only earlier
    // line boundaries, never an unfinished probe in the middle of a line.
    if (probe > startOffset_ && !skipPartialLine_) pushPrevStart(startOffset_);
    while (prevCount_ && prevStarts_[prevCount_ - 1] >= probe) --prevCount_;
    resetFrom(encoding, probe, probe > 0u);
    return true;
}

bool ChapterScanner::startNear(uint32_t offset) {
    constexpr uint32_t lookBack = 8192;
    const bool ahead = offset > cursor_ && offset - cursor_ > 2 * lookBack;
    const bool behind = offset < startOffset_ && startOffset_ - offset > 2 * lookBack;
    if (!ahead && !behind) return false;
    return jumpWindowTo(encoding_, offset > lookBack ? offset - lookBack : 0u);
}

bool ChapterScanner::follow(uint32_t offset, uint32_t fileSize, int direction) {
    if (offset < startOffset_) return loadPrevWindow(encoding_);
    if (!complete_ && offset >= scannedThrough()) return false;
    // A probe in the middle of a long chapter can miss its heading. Restore
    // the earlier group rather than treating the next heading as the current one.
    if (hasPrevWindow() && (!count_ || entries_[0].byteOffset > offset ||
        (direction < 0 && (count_ < 2 || entries_[1].byteOffset > offset)))) {
        return loadPrevWindow(encoding_);
    }
    if (!hasMoreAfter(fileSize) ||
        (offset < cursor_ && !(direction > 0 && offset >= entries_[count_ - 1].byteOffset))) return false;
    pushPrevStart(startOffset_);
    entries_[0] = entries_[count_ - 2];
    entries_[1] = entries_[count_ - 1];
    startOffset_ = entries_[0].byteOffset;
    count_ = 2;
    complete_ = false;
    return true;
}

bool ChapterScanner::isChapterHeading(const char* line, size_t len) {
    trimSpaces(line, len);
    return isChapterHeadingTrimmed(line, len);
}

void ChapterScanner::flushCurrentLine() {
    if (lineLen_ > 0 && !lineTruncated_ && count_ < kMaxChapters) {
        const char* clean = lineBuf_;
        size_t cleanLen = lineLen_;
        trimSpaces(clean, cleanLen);
        if (isChapterHeadingTrimmed(clean, cleanLen)) {
            ChapterEntry& e = entries_[count_++];
            e.byteOffset = lineStart_;
            copyUtf8Ellipsis(e.title, sizeof(e.title), clean, cleanLen);
        }
    }
    lineLen_ = 0;
    lineTruncated_ = false;
}

bool ChapterScanner::scanStep(const core::IReadStream& stream, uint32_t maxBytes) {
    if (complete_) return true;
    const uint32_t total = stream.size();
    if (!maxBytes && cursor_ < total) return false;
    // Only the last scalar/CRLF (+3) and an initial BOM (+3) may cross the
    // budget. Don't read another full window that the next slice will discard.
    const uint32_t end = cursor_ + std::min(maxBytes, total - cursor_);
    const uint32_t extra = cursor_ ? 3u : 6u;
    StreamWindow window(stream, end + std::min(extra, total - end));
    TextDecoder decoder(window, encoding_, cursor_);
    if (decoder.readError()) return false;
    cursor_ = decoder.offset();
    const uint32_t limit = cursor_ + std::min(maxBytes, total - cursor_);
    while (cursor_ < limit && count_ < kMaxChapters) {
        DecodedChar ch;
        if (!decoder.next(ch)) return false;
        cursor_ = ch.end;
        if (skipPartialLine_) {
            if (ch.codepoint == '\n') {
                // Restoring this group must not turn a line suffix into a heading.
                startOffset_ = cursor_;
                skipPartialLine_ = false;
                lineLen_ = 0;
                lineTruncated_ = false;
            }
            continue;
        }
        if (ch.codepoint == '\n') {
            flushCurrentLine();
        } else if (!lineTruncated_) {
            if (!lineLen_) lineStart_ = ch.start;
            char bytes[4];
            const size_t len = encodeUtf8(ch.codepoint, bytes);
            if (!ch.codepoint || lineLen_ + len >= sizeof(lineBuf_)) {
                lineTruncated_ = true;
            } else {
                std::memcpy(lineBuf_ + lineLen_, bytes, len);
                lineLen_ += len;
            }
        }
    }

    if (cursor_ >= total || count_ >= kMaxChapters) {
        if (!skipPartialLine_ && (lineLen_ > 0 || lineTruncated_) && count_ < kMaxChapters) {
            flushCurrentLine();
        }
        complete_ = true;
    }
    return complete_;
}

void ChapterScanner::scanAll(const core::IReadStream& stream, TextEncoding encoding) {
    reset(encoding);
    uint32_t before;
    do {
        before = cursor_;
    } while (!scanStep(stream, 32768) && cursor_ > before);
}

}  // namespace reader
