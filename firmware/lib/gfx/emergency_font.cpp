#include "emergency_font.h"
#include "progmem.h"

namespace gfx {
namespace {

template <typename Codepoint>
struct VariableGlyph {
    Codepoint codepoint;
    uint16_t offset;
    uint8_t width, height, advance;
    int8_t offsetY;
};

// Each set bit denotes one full-width 11x11 packed glyph, in codepoint order.
struct GlyphBlock {
    uint16_t block;
    uint16_t first;
    uint32_t mask;
};

// For each group of 16 glyphs, bit i marks a reference to an earlier pattern.
struct ColumnGroup {
    uint16_t repeats;
    uint16_t firstRef;
};

#if defined(INKSLIP_GENERATED_ASSETS)
#include "generated/emergency_font_data.inc"
#else
#include "emergency_font_data.inc"
#endif

static_assert(sizeof(VariableGlyph<uint16_t>) == 8 && sizeof(VariableGlyph<uint32_t>) == 12);
static_assert(kLeftRefBits <= 16 && kRightRefBits <= 16);
static_assert(sizeof(ColumnGroup) == 4 && sizeof(kLeftGroups) == sizeof(kRightGroups));

static_assert(sizeof(kEmergencyVariable) / sizeof(kEmergencyVariable[0]) >= 95u,
              "Emergency Font must include all 95 printable ASCII glyphs");

uint16_t rankBefore(uint32_t mask, uint32_t bit) {
    uint16_t count = 0;
    for (uint32_t lower = mask & (bit - 1u); lower; lower &= lower - 1u) ++count;
    return count;
}

uint16_t columnIndex(uint16_t index, const ColumnGroup* groups, const uint16_t* refs, unsigned width) {
    const ColumnGroup* group = groups + index / 16u;
    const uint16_t mask = INKSLIP_PGM_READ_U16(&group->repeats);
    const uint16_t bit = 1u << (index & 15u);
    const uint16_t prior = INKSLIP_PGM_READ_U16(&group->firstRef) + rankBefore(mask, bit);
    // Each earlier glyph contributed either a reference or one new pattern.
    if (!(mask & bit)) return index - prior;
    const unsigned offset = prior * width;
    const uint16_t* word = refs + (offset >> 4);
    // The generator appends a zero word for the last two-word window.
    const uint32_t pair = INKSLIP_PGM_READ_U16(word) | (uint32_t(INKSLIP_PGM_READ_U16(word + 1)) << 16);
    return (pair >> (offset & 15u)) & ((1u << width) - 1u);
}

uint16_t rowBits(const uint8_t* data, unsigned bit, unsigned width) {
    const uint8_t* p = data + (bit >> 3);
    const uint16_t window = (uint16_t(p[0]) << 8) | p[1];
    return (window >> (16u - (bit & 7u) - width)) & ((1u << width) - 1u);
}

bool packedIndex(uint32_t cp, uint16_t& index) {
    if (cp < 0x80u || cp > 0x10FFFFu) return false;
    const uint32_t block = cp >> 5;
    size_t lo = 0, hi = sizeof(kEmergencyBlocks) / sizeof(kEmergencyBlocks[0]);
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        const uint16_t key = INKSLIP_PGM_READ_U16(&kEmergencyBlocks[mid].block);
        if (key < block) {
            lo = mid + 1;
        } else if (key > block) {
            hi = mid;
        } else {
            const uint32_t mask = INKSLIP_PGM_READ_U32(&kEmergencyBlocks[mid].mask);
            const uint32_t bit = 1u << (cp & 31u);
            if (!(mask & bit)) return false;
            index = INKSLIP_PGM_READ_U16(&kEmergencyBlocks[mid].first) + rankBefore(mask, bit);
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
           sizeof(kLeftGroups) + sizeof(kLeftRefs) + sizeof(kLeftBits) +
           sizeof(kRightGroups) + sizeof(kRightRefs) + sizeof(kRightBits) +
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
    advance = entry.advance;
    return true;
}

bool EmergencyFont::loadGlyph(uint32_t cp, GlyphMetrics& out, uint8_t* buf, size_t cap) const {
    if (!buf) return false;
    uint16_t index;
    if (packedIndex(cp, index)) {
        if (cap < 24) return false;
        // Fetch only this glyph's two patterns, including the last row's lookahead.
        const uint32_t leftBit = columnIndex(index, kLeftGroups, kLeftRefs, kLeftRefBits) * 44u;
        const uint32_t rightBit = columnIndex(index, kRightGroups, kRightRefs, kRightRefBits) * 77u;
        uint8_t left[7], right[11];
        INKSLIP_PGM_MEMCPY(left, kLeftBits + (leftBit >> 3), sizeof(left));
        INKSLIP_PGM_MEMCPY(right, kRightBits + (rightBit >> 3), sizeof(right));
        buf[0] = buf[1] = 0;
        for (unsigned row = 0; row < 11; ++row) {
            const uint16_t ink = (rowBits(left, (leftBit & 7u) + row * 4u, 4) << 12) |
                                 (rowBits(right, (rightBit & 7u) + row * 7u, 7) << 5);
            buf[2 + 2 * row] = static_cast<uint8_t>(ink >> 8);
            buf[3 + 2 * row] = static_cast<uint8_t>(ink);
        }
        out = {12, 12, 12, 0, buf};
        return true;
    }
    GlyphEntry entry;
    if (!variableEntry(cp, entry)) return false;
    const size_t bytes = ((entry.width + 7u) / 8u) * entry.height;
    if (cap < bytes) return false;
    if (bytes) INKSLIP_PGM_MEMCPY(buf, kEmergencyVariableBits + entry.offset, bytes);
    out = {entry.width, entry.height, entry.advance, entry.offsetY, bytes ? buf : nullptr};
    return true;
}

}  // namespace gfx
