#pragma once

#include "font_format.h"

namespace gfx {

// Embedded 12px standard CJK ROM font (9,048 glyphs: GB2312 + General Standard Han extras +
// ASCII + UI, Fusion Pixel + Sarasa Gothic SC fallback, ~111 KiB PROGMEM, 0 B static RAM).
// Guarantees crisp offline CJK reading and menus even without MicroSD or /usr/fonts/.
class EmergencyFont final : public IFontSource {
public:
    static constexpr uint8_t kPixelSize = 12;
    static constexpr uint8_t kLineHeight = 14;

    uint8_t pixelSize() const override { return kPixelSize; }
    uint8_t lineHeight() const override { return kLineHeight; }
    bool measureAdvance(uint32_t codepoint, uint8_t& outAdvance) const override;
    bool hasFastMeasure() const override { return true; }
    bool loadGlyph(uint32_t codepoint, GlyphMetrics& out,
                   uint8_t* scratchBuf, size_t scratchCap) const override;

    static uint16_t glyphCount();
    static uint32_t dataHash();
    static uint32_t storageBytes();
};

}  // namespace gfx
