#include "stream_rfnt_font.h"

#include <cstring>
#include "progmem.h"

namespace gfx {

namespace {

// Sorted ascending: 26 most frequent CJK punctuation/quote codepoints whose advanceX may be
// either full-width or proportional depending on the source typeface (e.g. quotes in YaHei/WenKai).
static const uint16_t kCommonPunctCps[StreamRfntFont::kPunctCacheCount] INKSLIP_PROGMEM = {
    0x2014u,  // —
    0x2018u,  // ‘
    0x2019u,  // ’
    0x201Cu,  // “
    0x201Du,  // ”
    0x2026u,  // …
    0x3000u,  // 　 (ideographic space)
    0x3001u,  // 、
    0x3002u,  // 。
    0x3008u,  // 〈
    0x3009u,  // 〉
    0x300Au,  // 《
    0x300Bu,  // 》
    0x300Cu,  // 「
    0x300Du,  // 」
    0x300Eu,  // 『
    0x300Fu,  // 』
    0x3010u,  // 【
    0x3011u,  // 】
    0xFF01u,  // ！
    0xFF08u,  // （
    0xFF09u,  // ）
    0xFF0Cu,  // ，
    0xFF1Au,  // ：
    0xFF1Bu,  // ；
    0xFF1Fu,  // ？
};

int findCommonPunctSlot(uint32_t cp) {
    if (cp < 0x2014u || cp > 0xFF1Fu) return -1;
    int lo = 0;
    int hi = StreamRfntFont::kPunctCacheCount;
    while (lo < hi) {
        const int mid = lo + ((hi - lo) >> 1);
        const uint32_t v = INKSLIP_PGM_READ_U16(&kCommonPunctCps[mid]);
        if (v < cp) {
            lo = mid + 1;
        } else if (v > cp) {
            hi = mid;
        } else {
            return mid;
        }
    }
    return -1;
}

}  // namespace

template <uint16_t CacheSlots, size_t MaxGlyphBytes>
uint16_t BasicStreamRfntFont<CacheSlots, MaxGlyphBytes>::nextTick() const {
    if (useTick_ == 0xFFFFu) {
        // Halve ages on wrap so relative LRU ordering stays intact in 16 bits.
        for (uint16_t i = 0; i < kCacheSlots; ++i) {
            cache_[i].lastUsed = static_cast<uint16_t>(cache_[i].lastUsed >> 1);
        }
        useTick_ = 0x7FFFu;
    }
    return ++useTick_;
}

template <uint16_t CacheSlots, size_t MaxGlyphBytes>
bool BasicStreamRfntFont<CacheSlots, MaxGlyphBytes>::open(const core::IReadStream* stream) {
    close();
    if (!stream || stream->size() < sizeof(RfntHeader)) {
        return false;
    }
    RfntHeader h{};
    if (stream->readAt(0, reinterpret_cast<uint8_t*>(&h), sizeof(h)) != sizeof(h)) {
        return false;
    }
    if (std::memcmp(h.magic, "RFNT", 4) != 0 || h.version != 1) {
        return false;
    }
    const uint32_t streamSize = stream->size();
    const uint32_t maxEntries =
        (streamSize - static_cast<uint32_t>(sizeof(RfntHeader))) /
        static_cast<uint32_t>(sizeof(RfntGlyphEntry));
    if (h.glyphCount > maxEntries) {
        return false;
    }
    header_ = h;
    stream_ = stream;

    // Pre-cache ASCII advanceX (U+0020..U+007E) from the head of the sorted glyph table
    // so pagination never needs per-character Flash seeks for ASCII.
    std::memset(asciiAdv_, 0, sizeof(asciiAdv_));
    RfntGlyphEntry batch[16]{};
    uint32_t idx = 0;
    uint32_t searchLo = 0;
    while (idx < header_.glyphCount) {
        const uint32_t take = ((header_.glyphCount - idx) < 16u) ? (header_.glyphCount - idx) : 16u;
        const uint32_t off = static_cast<uint32_t>(sizeof(RfntHeader)) +
                             idx * static_cast<uint32_t>(sizeof(RfntGlyphEntry));
        const size_t want = take * sizeof(RfntGlyphEntry);
        if (stream_->readAt(off, reinterpret_cast<uint8_t*>(batch), want) != want) {
            break;
        }
        bool pastAscii = false;
        for (uint32_t i = 0; i < take; ++i) {
            const uint32_t cp = batch[i].codepoint;
            if (cp > 0x7Eu) {
                searchLo = idx + i;
                pastAscii = true;
                break;
            }
            if (cp >= 0x20u) {
                asciiAdv_[cp - 0x20u] = batch[i].advanceX;
            }
        }
        if (pastAscii) break;
        idx += take;
        searchLo = idx;
    }

    // Pre-cache exact advanceX for common CJK punctuation below U+4E00 first, then locate the
    // CJK Unified Ideographs bracket [U+4E00, U+A000), then probe full-width punctuation (>= U+FF01)
    // from cjkEndIdx so open() only crosses the large CJK table once instead of twice.
    std::memset(punctAdv_, 0, sizeof(punctAdv_));
    uint8_t nextPunct = 0u;
    for (; nextPunct < kPunctCacheCount; ++nextPunct) {
        const uint16_t target = INKSLIP_PGM_READ_U16(&kCommonPunctCps[nextPunct]);
        if (target >= 0x4E00u) break;
        uint32_t foundIdx = searchLo;
        RfntGlyphEntry e{};
        if (lowerBound(target, foundIdx, e, searchLo)) {
            if (e.codepoint == target) {
                punctAdv_[nextPunct] = e.advanceX;
            }
            searchLo = foundIdx;
        } else {
            searchLo = header_.glyphCount;
            break;
        }
    }

    // Probe whether this font covers CJK Unified Ideographs (U+4E00..U+9FFF) and record their
    // actual em-width via lower-bound search (so ASCII-only .rfnt files do not report false CJK hits).
    cjkIdeographAdv_ = 0;
    cjkLoIdx_ = 0;
    cjkHiIdx_ = 0;
    uint32_t cjkIdx = searchLo;
    RfntGlyphEntry cjkEntry{};
    if (lowerBound(0x4E00u, cjkIdx, cjkEntry, searchLo) &&
        cjkEntry.codepoint >= 0x4E00u && cjkEntry.codepoint <= 0x9FFFu) {
        cjkIdeographAdv_ = (cjkEntry.advanceX > 0u) ? cjkEntry.advanceX : header_.pixelSize;
    }
    uint32_t cjkEndIdx = cjkIdx;
    RfntGlyphEntry cjkEndEntry{};
    (void)lowerBound(0xA000u, cjkEndIdx, cjkEndEntry, cjkIdx);
    if (header_.glyphCount <= 65535u) {
        cjkLoIdx_ = static_cast<uint16_t>(cjkIdx);
        cjkHiIdx_ = static_cast<uint16_t>(cjkEndIdx);
    }

    searchLo = cjkEndIdx;
    for (; nextPunct < kPunctCacheCount; ++nextPunct) {
        const uint16_t target = INKSLIP_PGM_READ_U16(&kCommonPunctCps[nextPunct]);
        uint32_t foundIdx = searchLo;
        RfntGlyphEntry e{};
        if (lowerBound(target, foundIdx, e, searchLo)) {
            if (e.codepoint == target) {
                punctAdv_[nextPunct] = e.advanceX;
            }
            searchLo = foundIdx;
        } else {
            break;
        }
    }
    return true;
}

template <uint16_t CacheSlots, size_t MaxGlyphBytes>
void BasicStreamRfntFont<CacheSlots, MaxGlyphBytes>::close() {
    stream_ = nullptr;
    header_ = {};
    std::memset(asciiAdv_, 0, sizeof(asciiAdv_));
    std::memset(punctAdv_, 0, sizeof(punctAdv_));
    cjkIdeographAdv_ = 0;
    cjkLoIdx_ = 0;
    cjkHiIdx_ = 0;
    for (uint16_t i = 0; i < kCacheSlots; ++i) {
        cache_[i].valid = false;
    }
    useTick_ = 0;
    cacheHits_ = 0;
    cacheMisses_ = 0;
}

template <uint16_t CacheSlots, size_t MaxGlyphBytes>
bool BasicStreamRfntFont<CacheSlots, MaxGlyphBytes>::lowerBound(uint32_t codepoint, uint32_t& loOut,
                                RfntGlyphEntry& entryOut, uint32_t loStart, uint32_t hiEnd) const {
    const uint32_t hiLimit = (hiEnd < header_.glyphCount) ? hiEnd : header_.glyphCount;
    if (!stream_ || loStart >= hiLimit) {
        loOut = hiLimit;
        return false;
    }
    auto readEntry = [&](uint32_t index, RfntGlyphEntry& out) -> bool {
        const uint32_t off = static_cast<uint32_t>(sizeof(RfntHeader)) +
                             index * static_cast<uint32_t>(sizeof(RfntGlyphEntry));
        return stream_->readAt(off, reinterpret_cast<uint8_t*>(&out), sizeof(out)) == sizeof(out);
    };

    uint32_t lo = loStart;
    uint32_t hi = hiLimit;
    bool haveHiEntry = false;
    RfntGlyphEntry hiEntry{};
    if (loStart > 0u && hiEnd == 0xFFFFFFFFu) {
        // Monotonic callers (font open punctuation probe) advance the lower bound across
        // nearby sorted targets. Gallop forward first so tightly clustered codepoints take
        // a few reads instead of a full binary search over the remaining glyph table.
        RfntGlyphEntry first{};
        if (!readEntry(loStart, first)) {
            loOut = hiLimit;
            return false;
        }
        if (first.codepoint >= codepoint) {
            loOut = loStart;
            entryOut = first;
            return true;
        }
        uint32_t known = loStart;
        uint32_t step = 1u;
        while (true) {
            if (step >= hiLimit - known) {
                lo = known + 1u;
                hi = hiLimit;
                break;
            }
            const uint32_t probe = known + step;
            RfntGlyphEntry e{};
            if (!readEntry(probe, e)) {
                loOut = hiLimit;
                return false;
            }
            if (e.codepoint >= codepoint) {
                lo = known + 1u;
                hi = probe;
                hiEntry = e;
                haveHiEntry = true;
                break;
            }
            known = probe;
            step <<= 1u;
        }
        if (lo >= hiLimit) {
            loOut = hiLimit;
            return false;
        }
    }

    // Narrow to <= 16 entries (192 B <= 256 B stack cap) and finish the tail in a single readAt().
    constexpr uint32_t kBatchEntries = 16u;
    while (hi - lo > kBatchEntries) {
        const uint32_t mid = lo + ((hi - lo) >> 1);
        RfntGlyphEntry e{};
        if (!readEntry(mid, e)) {
            loOut = hiLimit;
            return false;
        }
        if (e.codepoint < codepoint) {
            lo = mid + 1u;
        } else {
            hi = mid;
            hiEntry = e;
            haveHiEntry = true;
        }
    }
    if (lo < hi) {
        const uint32_t count = hi - lo;
        RfntGlyphEntry batch[kBatchEntries]{};
        const uint32_t off = static_cast<uint32_t>(sizeof(RfntHeader)) +
                             lo * static_cast<uint32_t>(sizeof(RfntGlyphEntry));
        const size_t want = static_cast<size_t>(count) * sizeof(RfntGlyphEntry);
        if (stream_->readAt(off, reinterpret_cast<uint8_t*>(batch), want) != want) {
            loOut = hiLimit;
            return false;
        }
        uint32_t bLo = 0u;
        uint32_t bHi = count;
        while (bLo < bHi) {
            const uint32_t bMid = bLo + ((bHi - bLo) >> 1);
            if (batch[bMid].codepoint < codepoint) {
                bLo = bMid + 1u;
            } else {
                bHi = bMid;
            }
        }
        lo += bLo;
        if (bLo < count) {
            loOut = lo;
            entryOut = batch[bLo];
            return true;
        }
    }
    loOut = lo;
    if (lo >= hiLimit) {
        return false;
    }
    if (haveHiEntry) {
        entryOut = hiEntry;
        return true;
    }
    return readEntry(lo, entryOut);
}

template <uint16_t CacheSlots, size_t MaxGlyphBytes>
bool BasicStreamRfntFont<CacheSlots, MaxGlyphBytes>::findEntry(uint32_t codepoint,
                                                               RfntGlyphEntry& out) const {
    if (!stream_ || header_.glyphCount == 0u) return false;
    uint32_t lo = 0u;
    uint32_t hi = header_.glyphCount;

    if (codepoint <= 0x7Eu) {
        // Table is strictly sorted by codepoint, so ASCII cannot sit past index codepoint.
        const uint32_t cap = codepoint + 1u;
        if (cap < hi) hi = cap;
    } else if (header_.glyphCount <= 65535u) {
        if (codepoint < 0x4E00u) {
            if (cjkLoIdx_ < hi) hi = cjkLoIdx_;
        } else if (codepoint <= 0x9FFFu) {
            lo = cjkLoIdx_;
            if (cjkHiIdx_ < hi) hi = cjkHiIdx_;
            if (hi > lo && (hi - lo) > 16u) {
                const uint32_t span = hi - lo;
                const uint32_t guess = lo + static_cast<uint32_t>(
                    (static_cast<uint64_t>(codepoint - 0x4E00u) * span) / (0xA000u - 0x4E00u));
                const uint32_t probe = (guess < hi) ? guess : (hi - 1u);
                const uint32_t off = static_cast<uint32_t>(sizeof(RfntHeader)) +
                                     probe * static_cast<uint32_t>(sizeof(RfntGlyphEntry));
                RfntGlyphEntry e{};
                if (stream_->readAt(off, reinterpret_cast<uint8_t*>(&e), sizeof(e)) != sizeof(e)) {
                    return false;
                }
                if (e.codepoint == codepoint) {
                    out = e;
                    return true;
                }
                auto readAtIdx = [&](uint32_t index, RfntGlyphEntry& dst) -> bool {
                    const uint32_t entryOff = static_cast<uint32_t>(sizeof(RfntHeader)) +
                                              index * static_cast<uint32_t>(sizeof(RfntGlyphEntry));
                    return stream_->readAt(entryOff, reinterpret_cast<uint8_t*>(&dst), sizeof(dst)) == sizeof(dst);
                };
                if (e.codepoint < codepoint) {
                    uint32_t known = probe;
                    uint32_t step = 16u;
                    while (step < hi - known) {
                        const uint32_t next = known + step;
                        RfntGlyphEntry g{};
                        if (!readAtIdx(next, g)) return false;
                        if (g.codepoint == codepoint) {
                            out = g;
                            return true;
                        }
                        if (g.codepoint > codepoint) {
                            lo = known + 1u;
                            hi = next;
                            break;
                        }
                        known = next;
                        step <<= 1u;
                    }
                    if (lo < known + 1u) lo = known + 1u;
                } else {
                    uint32_t known = probe;
                    uint32_t step = 16u;
                    while (step <= known - lo) {
                        const uint32_t next = known - step;
                        RfntGlyphEntry g{};
                        if (!readAtIdx(next, g)) return false;
                        if (g.codepoint == codepoint) {
                            out = g;
                            return true;
                        }
                        if (g.codepoint < codepoint) {
                            lo = next + 1u;
                            hi = known;
                            break;
                        }
                        known = next;
                        step <<= 1u;
                    }
                    if (hi > known) hi = known;
                }
            }
        } else {
            lo = cjkHiIdx_;
        }
    }

    uint32_t idx = lo;
    return lowerBound(codepoint, idx, out, lo, hi) && out.codepoint == codepoint;
}

template <uint16_t CacheSlots, size_t MaxGlyphBytes>
bool BasicStreamRfntFont<CacheSlots, MaxGlyphBytes>::measureAdvance(
    uint32_t codepoint, uint8_t& outAdvance) const {
    if (!stream_) return false;
    if (codepoint >= 0x20u && codepoint <= 0x7Eu) {
        const uint8_t adv = asciiAdv_[codepoint - 0x20u];
        if (adv != 0u) {
            outAdvance = adv;
            return true;
        }
        return false;
    }
    // CJK Unified Ideographs share a consistent em-width when present in this .rfnt.
    if (codepoint >= 0x4E00u && codepoint <= 0x9FFFu) {
        if (cjkIdeographAdv_ != 0u) {
            outAdvance = cjkIdeographAdv_;
            return true;
        }
        return false;
    }
    const int punctSlot = findCommonPunctSlot(codepoint);
    if (punctSlot >= 0) {
        const uint8_t adv = punctAdv_[punctSlot];
        if (adv != 0u) {
            outAdvance = adv;
            return true;
        }
        return false;
    }
    for (uint16_t i = 0; i < kCacheSlots; ++i) {
        if (cache_[i].valid && cache_[i].codepoint == codepoint) {
            outAdvance = cache_[i].advanceX;
            return true;
        }
    }
    RfntGlyphEntry e{};
    if (findEntry(codepoint, e)) {
        outAdvance = e.advanceX;
        return true;
    }
    return false;
}

template <uint16_t CacheSlots, size_t MaxGlyphBytes>
bool BasicStreamRfntFont<CacheSlots, MaxGlyphBytes>::loadGlyph(
    uint32_t codepoint, GlyphMetrics& out, uint8_t* scratchBuf, size_t scratchCap) const {
    if (!stream_) return false;

    // 1) Check fixed-capacity LRU cache
    uint16_t victim = 0;
    uint16_t oldestTick = 0xFFFFu;
    for (uint16_t i = 0; i < kCacheSlots; ++i) {
        if (cache_[i].valid && cache_[i].codepoint == codepoint) {
            cache_[i].lastUsed = nextTick();
            ++cacheHits_;
            out.width = cache_[i].width;
            out.height = cache_[i].height;
            out.advanceX = cache_[i].advanceX;
            out.offsetY = cache_[i].offsetY;
            out.bitmap = (cache_[i].bitmapLen > 0) ? cache_[i].bitmap : nullptr;
            return true;
        }
        if (!cache_[i].valid) {
            victim = i;
            oldestTick = 0;
        } else if (oldestTick > 0 && cache_[i].lastUsed < oldestTick) {
            oldestTick = cache_[i].lastUsed;
            victim = i;
        }
    }

    // 2) Cache miss: binary search in stream
    ++cacheMisses_;
    RfntGlyphEntry e{};
    if (!findEntry(codepoint, e)) {
        return false;
    }

    const size_t rowBytes = (static_cast<size_t>(e.width) + 7u) / 8u;
    const size_t bmpBytes = rowBytes * static_cast<size_t>(e.height);
    const uint32_t streamSize = stream_->size();
    if (bmpBytes > streamSize || e.bitmapOffset > streamSize - bmpBytes) {
        return false;
    }

    // Store in LRU slot if it fits; otherwise read directly into caller scratch buffer
    if (bmpBytes <= kMaxGlyphBytes) {
        CacheSlot& slot = cache_[victim];
        // A short read may already have overwritten part of the victim bitmap.
        // Invalidate it first so a failed miss cannot return corrupted old data.
        slot.valid = false;
        if (bmpBytes > 0 && stream_->readAt(e.bitmapOffset, slot.bitmap, bmpBytes) != bmpBytes) {
            return false;
        }
        slot.codepoint = codepoint;
        slot.lastUsed = nextTick();
        slot.width = e.width;
        slot.height = e.height;
        slot.advanceX = e.advanceX;
        slot.offsetY = e.offsetY;
        slot.bitmapLen = static_cast<uint8_t>(bmpBytes);
        slot.valid = true;

        out.width = slot.width;
        out.height = slot.height;
        out.advanceX = slot.advanceX;
        out.offsetY = slot.offsetY;
        out.bitmap = (bmpBytes > 0) ? slot.bitmap : nullptr;
        return true;
    }

    if (!scratchBuf || bmpBytes > scratchCap) {
        return false;
    }
    if (bmpBytes > 0 && stream_->readAt(e.bitmapOffset, scratchBuf, bmpBytes) != bmpBytes) {
        return false;
    }
    out.width = e.width;
    out.height = e.height;
    out.advanceX = e.advanceX;
    out.offsetY = e.offsetY;
    out.bitmap = (bmpBytes > 0) ? scratchBuf : nullptr;
    return true;
}

template class BasicStreamRfntFont<36u, 72u>;
template class BasicStreamRfntFont<8u, 72u>;

}  // namespace gfx
