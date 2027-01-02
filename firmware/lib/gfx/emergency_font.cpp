#include "emergency_font.h"
#include "progmem.h"

namespace gfx {
namespace {

template <typename Codepoint>
struct VariableGlyph {
    Codepoint codepoint;
    uint16_t offset;
    // Packed metrics: w[0:3], h[4:7], adv12[8], (offsetY + 16)[9:13].
    uint16_t metrics;
};

// Each set bit denotes one full-width 11x11 packed glyph, in codepoint order.
struct GlyphBlock {
    uint16_t block;
    uint16_t first;
    uint32_t lo;
    uint32_t hi;
};

#if defined(INKSLIP_GENERATED_ASSETS)
#include "generated/emergency_font_data.inc"
#else
#include "emergency_font_data.inc"
#endif

static_assert(sizeof(VariableGlyph<uint16_t>) == 6 && sizeof(VariableGlyph<uint32_t>) == 8);
static_assert(sizeof(GlyphBlock) == 12);
static_assert(kLeftRefBits <= 16 && kRightRefBits <= 16);
static_assert(kRightHuffMaxLen <= 15 && kRightOffBits <= 32);
static_assert(sizeof(kLeftGroupMasks) == sizeof(kRightGroupMasks));
static_assert(sizeof(kLeftGroupFirst) == sizeof(kRightGroupFirst));

static_assert(sizeof(kEmergencyVariable) / sizeof(kEmergencyVariable[0]) >= 95u,
              "Emergency Font must include all 95 printable ASCII glyphs");

uint16_t popcount32(uint32_t v) {
    uint16_t count = 0;
    for (; v; v &= v - 1u) ++count;
    return count;
}

uint16_t rankBefore(uint32_t mask, uint32_t bit) {
    return popcount32(mask & (bit - 1u));
}

uint32_t readPackedBits(const uint16_t* words, unsigned index, unsigned width) {
    const unsigned offset = index * width;
    const uint16_t* word = words + (offset >> 4);
    const unsigned shift = offset & 15u;
    uint32_t value = uint32_t(INKSLIP_PGM_READ_U16(word)) >> shift;
    const unsigned avail = 16u - shift;
    if (width > avail) {
        value |= uint32_t(INKSLIP_PGM_READ_U16(word + 1)) << avail;
        if (width > avail + 16u) {
            value |= uint32_t(INKSLIP_PGM_READ_U16(word + 2)) << (avail + 16u);
        }
    }
    return width >= 32u ? value : (value & ((1u << width) - 1u));
}

uint16_t columnIndex(uint16_t index, const uint32_t (*groupMasks)[2],
                     const uint16_t* groupFirst, const uint16_t* refs, unsigned width) {
    const unsigned g = index >> 6;
    const unsigned pos = index & 63u;
    const uint32_t lo = INKSLIP_PGM_READ_U32(&groupMasks[g][0]);
    uint16_t prior = INKSLIP_PGM_READ_U16(&groupFirst[g]);
    bool repeated;
    if (pos < 32u) {
        const uint32_t bit = 1u << pos;
        prior += rankBefore(lo, bit);
        repeated = (lo & bit) != 0u;
    } else {
        const uint32_t hi = INKSLIP_PGM_READ_U32(&groupMasks[g][1]);
        const uint32_t bit = 1u << (pos - 32u);
        prior += popcount32(lo) + rankBefore(hi, bit);
        repeated = (hi & bit) != 0u;
    }
    // Each earlier glyph contributed either a reference or one new pattern.
    if (!repeated) return index - prior;
    return static_cast<uint16_t>(readPackedBits(refs, prior, width));
}

uint16_t rowBits(const uint8_t* data, unsigned bit, unsigned width) {
    const uint8_t* p = data + (bit >> 3);
    const uint16_t window = (uint16_t(p[0]) << 8) | p[1];
    return (window >> (16u - (bit & 7u) - width)) & ((1u << width) - 1u);
}

void decodeRightPattern(uint16_t patIdx, uint8_t (&rows)[11]) {
    uint8_t counts[kRightHuffMaxLen + 1];
    INKSLIP_PGM_MEMCPY(counts, kRightHuffCounts, sizeof(counts));

    uint32_t bitPos = readPackedBits(kRightPatOffsets, patIdx >> 3, kRightOffBits);
    const unsigned skip = (patIdx & 7u) * 11u;
    const unsigned total = skip + 11u;

    uint32_t byteIdx = bitPos >> 3;
    uint32_t buf = 0;
    uint8_t bitsInBuf = 0;
    uint8_t drop = static_cast<uint8_t>(bitPos & 7u);

    auto refill = [&]() {
        while (bitsInBuf <= 24u && byteIdx < sizeof(kRightHuffBits)) {
            uint8_t b = INKSLIP_PGM_READ_U8(&kRightHuffBits[byteIdx++]);
            if (drop) {
                b = static_cast<uint8_t>(b << drop);
                const uint8_t avail = static_cast<uint8_t>(8u - drop);
                buf |= uint32_t(b) << (24u - bitsInBuf);
                bitsInBuf = static_cast<uint8_t>(bitsInBuf + avail);
                drop = 0u;
            } else {
                buf |= uint32_t(b) << (24u - bitsInBuf);
                bitsInBuf = static_cast<uint8_t>(bitsInBuf + 8u);
            }
        }
    };

    for (unsigned s = 0; s < total; ++s) {
        refill();
        uint32_t code = 0;
        uint32_t first = 0;
        uint16_t symIdx = 0;
        uint8_t sym = 0;
        for (unsigned len = 1; len <= kRightHuffMaxLen; ++len) {
            code = (code << 1) | (buf >> 31);
            buf <<= 1;
            --bitsInBuf;
            const uint8_t c = counts[len];
            if (code - first < c) {
                sym = INKSLIP_PGM_READ_U8(&kRightHuffSyms[symIdx + (code - first)]);
                break;
            }
            first = (first + c) << 1;
            symIdx = static_cast<uint16_t>(symIdx + c);
        }
        if (s >= skip) rows[s - skip] = sym;
    }
}

bool packedIndex(uint32_t cp, uint16_t& index) {
    if (cp < 0x80u || cp > 0x10FFFFu) return false;
    const uint32_t block = cp >> 6;
    size_t lo = 0, hi = sizeof(kEmergencyBlocks) / sizeof(kEmergencyBlocks[0]);
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        const uint16_t key = INKSLIP_PGM_READ_U16(&kEmergencyBlocks[mid].block);
        if (key < block) {
            lo = mid + 1;
        } else if (key > block) {
            hi = mid;
        } else {
            const uint32_t maskLo = INKSLIP_PGM_READ_U32(&kEmergencyBlocks[mid].lo);
            const unsigned pos = cp & 63u;
            if (pos < 32u) {
                const uint32_t bit = 1u << pos;
                if (!(maskLo & bit)) return false;
                index = INKSLIP_PGM_READ_U16(&kEmergencyBlocks[mid].first) + rankBefore(maskLo, bit);
            } else {
                const uint32_t maskHi = INKSLIP_PGM_READ_U32(&kEmergencyBlocks[mid].hi);
                const uint32_t bit = 1u << (pos - 32u);
                if (!(maskHi & bit)) return false;
                index = INKSLIP_PGM_READ_U16(&kEmergencyBlocks[mid].first) +
                        popcount32(maskLo) + rankBefore(maskHi, bit);
            }
            return true;
        }
    }
    return false;
}

bool variableEntry(uint32_t cp, GlyphEntry& entry) {
    if (cp < 0x20u) return false;
    // Printable ASCII (0x20..0x7E) is always the first contiguous 95-entry run.
    if (cp <= 0x7Eu) {
        INKSLIP_PGM_MEMCPY(&entry, &kEmergencyVariable[cp - 0x20u], sizeof(entry));
        return true;
    }
    size_t lo = 95, hi = sizeof(kEmergencyVariable) / sizeof(kEmergencyVariable[0]);
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        const auto* codepoint = &kEmergencyVariable[mid].codepoint;
        const uint32_t key = sizeof(*codepoint) == 2 ? INKSLIP_PGM_READ_U16(codepoint)
                                                     : INKSLIP_PGM_READ_U32(codepoint);
        if (key < cp) {
            lo = mid + 1;
        } else if (key > cp) {
            hi = mid;
        } else {
            INKSLIP_PGM_MEMCPY(&entry, &kEmergencyVariable[mid], sizeof(entry));
            return true;
        }
    }
    return false;
}

}  // namespace

uint16_t EmergencyFont::glyphCount() { return kEmergencyGlyphCount; }
uint32_t EmergencyFont::dataHash() { return kEmergencyFontHash; }
uint32_t EmergencyFont::storageBytes() {
    return sizeof(kEmergencyBlocks) +
           sizeof(kLeftGroupMasks) + sizeof(kLeftGroupFirst) + sizeof(kLeftRefs) + sizeof(kLeftBits) +
           sizeof(kRightGroupMasks) + sizeof(kRightGroupFirst) + sizeof(kRightRefs) +
           sizeof(kRightHuffCounts) + sizeof(kRightHuffSyms) + sizeof(kRightPatOffsets) + sizeof(kRightHuffBits) +
           sizeof(kEmergencyVariable) + sizeof(kEmergencyVariableBits);
}

bool EmergencyFont::measureAdvance(uint32_t cp, uint8_t& advance) const {
    uint16_t index;
    if (packedIndex(cp, index)) {
        advance = kPixelSize;
        return true;
    }
    GlyphEntry entry;
    if (!variableEntry(cp, entry)) return false;
    advance = (entry.metrics & 0x100u) ? 12u : 6u;
    return true;
}

bool EmergencyFont::loadGlyph(uint32_t cp, GlyphMetrics& out, uint8_t* buf, size_t cap) const {
    if (!buf) return false;
    uint16_t index;
    if (packedIndex(cp, index)) {
        if (cap < 24) return false;
        // Fetch only this glyph's left pattern and decode its right Huffman pattern.
        const uint32_t leftBit = columnIndex(index, kLeftGroupMasks, kLeftGroupFirst, kLeftRefs, kLeftRefBits) * 44u;
        const uint16_t rightPat = columnIndex(index, kRightGroupMasks, kRightGroupFirst, kRightRefs, kRightRefBits);
        uint8_t left[7];
        uint8_t rightRows[11];
        INKSLIP_PGM_MEMCPY(left, kLeftBits + (leftBit >> 3), sizeof(left));
        decodeRightPattern(rightPat, rightRows);
        buf[0] = buf[1] = 0;
        for (unsigned row = 0; row < 11; ++row) {
            const uint16_t ink = (rowBits(left, (leftBit & 7u) + row * 4u, 4) << 12) |
                                 (uint16_t(rightRows[row]) << 5);
            buf[2 + 2 * row] = static_cast<uint8_t>(ink >> 8);
            buf[3 + 2 * row] = static_cast<uint8_t>(ink);
        }
        out = {12, 12, 12, 0, buf};
        return true;
    }
    GlyphEntry entry;
    if (!variableEntry(cp, entry)) return false;
    const uint8_t w = static_cast<uint8_t>(entry.metrics & 0xFu);
    const uint8_t h = static_cast<uint8_t>((entry.metrics >> 4) & 0xFu);
    const uint8_t adv = (entry.metrics & 0x100u) ? 12u : 6u;
    const int8_t offsetY = static_cast<int8_t>(static_cast<int>((entry.metrics >> 9) & 0x1Fu) - 16);
    const size_t bytes = ((w + 7u) / 8u) * h;
    if (cap < bytes) return false;
    if (bytes) INKSLIP_PGM_MEMCPY(buf, kEmergencyVariableBits + entry.offset, bytes);
    out = {w, h, adv, offsetY, bytes ? buf : nullptr};
    return true;
}

}  // namespace gfx
