#include "thumbnail.h"
#include "progmem.h"

namespace gfx {
namespace {

constexpr uint8_t kThreshold[16] INKSLIP_PROGMEM = {
      8, 136,  40, 168,
    200,  72, 232, 104,
     56, 184,  24, 152,
    248, 120, 216,  88,
};

}  // namespace

bool ditherBlack(uint8_t gray, uint16_t x, uint16_t y) {
    return gray < INKSLIP_PGM_READ_U8(kThreshold + (y & 3u) * 4u + (x & 3u));
}

core::Rect fitImage(uint16_t width, uint16_t height, core::Rect area) {
    if (!width || !height || area.empty()) return {};
    int32_t w = width, h = height;
    if (w > area.w) {
        w = area.w;
        h = w * height / width;
    }
    if (h > area.h) {
        h = area.h;
        w = h * width / height;
    }
    if (!w) w = 1;
    if (!h) h = 1;
    return {static_cast<int16_t>(area.x + (area.w - w) / 2),
            static_cast<int16_t>(area.y + (area.h - h) / 2),
            static_cast<int16_t>(w), static_cast<int16_t>(h)};
}

}  // namespace gfx
