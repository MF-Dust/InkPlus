#include "thumbnail.h"
#include "progmem.h"

namespace gfx {
namespace {

// 8x8 toroidal Void-and-Cluster blue-noise threshold matrix (values 2..254 step 4).
// Eliminates the regular 4x4 grid artifacts on low-DPI 1-bit e-ink panels with 0 B RAM cost.
constexpr uint8_t kThreshold[64] INKSLIP_PROGMEM = {
    234, 214, 162,  50, 146,  74, 202,  38,
    126,  86,   6, 118, 242,  90, 158,  54,
    186,  66, 206, 174,  34, 218,  10, 250,
     26, 138, 238, 106,  62, 134, 114, 166,
     94,  46, 154,  14, 230, 194,  78, 210,
    226, 122, 198,  82, 170,  42, 150,   2,
    178,  70, 254,  30, 130,  98, 246,  58,
    142,  22, 102, 190, 222,  18, 182, 110,
};

}  // namespace

bool ditherBlack(uint8_t gray, uint16_t x, uint16_t y) {
    return gray < INKSLIP_PGM_READ_U8(kThreshold + (y & 7u) * 8u + (x & 7u));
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
