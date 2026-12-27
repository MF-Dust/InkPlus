#pragma once

#include "canvas.h"
#include <cstring>

namespace gfx {

bool ditherBlack(uint8_t gray, uint16_t x, uint16_t y);
core::Rect fitImage(uint16_t width, uint16_t height, core::Rect area);

// Both previews accumulate MSB-first pixels off screen, then draw the same
// completed bitmap under any clip. The decoder determines the space available.
template <size_t Capacity>
class Thumbnail {
public:
    void reset(uint16_t width, uint16_t height, core::Rect area) {
        core::Rect target = fitImage(width, height, area);
        while (((target.w + 7u) / 8u) * target.h > Capacity) {
            // Reduce pitch one byte at a time. Even a single-byte row must fit.
            if (target.w <= 8) area.h = static_cast<int16_t>(Capacity);
            else area.w = static_cast<int16_t>(((target.w - 1) / 8) * 8);
            target = fitImage(width, height, area);
        }
        width_ = target.w;
        height_ = target.h;
        std::memset(bits_, 0, sizeof(bits_));
    }

    uint16_t width() const { return width_; }
    uint16_t height() const { return height_; }

    // Each sample is written exactly once between resets.
    void sample(uint16_t x, uint16_t y, uint8_t gray) {
        if (ditherBlack(gray, x, y))
            bits_[y * ((width_ + 7u) / 8u) + x / 8u] |= static_cast<uint8_t>(0x80u >> (x & 7u));
    }

    void draw(Canvas& canvas, core::Rect target) const {
        if (target.w == width_ && target.h == height_)
            canvas.drawBitmap1Bpp(target.x, target.y, bits_, width_, height_, true);
        else
            canvas.drawBitmap1BppScaled(target.x, target.y, bits_, width_, height_, target.w, target.h, true);
    }

private:
    uint16_t width_ = 0, height_ = 0;
    uint8_t bits_[Capacity]{};
};

}  // namespace gfx
