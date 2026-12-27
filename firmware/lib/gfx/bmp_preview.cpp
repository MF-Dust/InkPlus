#include "bmp_preview.h"

namespace gfx {
namespace {

using core::ErrorCode;
using core::Status;

uint16_t le16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

uint32_t le32(const uint8_t* p) {
    return le16(p) | (static_cast<uint32_t>(le16(p + 2)) << 16);
}

uint8_t luma(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint8_t>((77u * r + 150u * g + 29u * b + 128u) >> 8);
}

}  // namespace

Status BmpPreview::begin(const core::IReadStream& source, core::Rect area) {
    cancel();
    if (area.empty()) return Status::Fail(ErrorCode::kInvalidArgument);
    if (source.size() < 54u) return Status::Fail(ErrorCode::kCorrupted);
    if (!source.readExact(0, row_, 54u)) return Status::Fail(ErrorCode::kIoError);
    if (row_[0] != 'B' || row_[1] != 'M' || le16(row_ + 26) != 1u)
        return Status::Fail(ErrorCode::kCorrupted);
    const uint32_t dib = le32(row_ + 14);
    if (dib != 40u && dib != 52u && dib != 56u && dib != 108u && dib != 124u)
        return Status::Fail(ErrorCode::kUnsupported);
    const uint32_t w = le32(row_ + 18);
    const uint32_t rawHeight = le32(row_ + 22);
    topDown_ = (rawHeight & 0x80000000u) != 0u;
    const uint32_t h = topDown_ ? 0u - rawHeight : rawHeight;
    if (!w || !h || w > kMaxSide || h > kMaxSide) return Status::Fail(ErrorCode::kUnsupported);
    depth_ = le16(row_ + 28);
    const uint32_t compression = le32(row_ + 30);
    if ((depth_ != 1u && depth_ != 4u && depth_ != 8u && depth_ != 16u && depth_ != 24u) ||
        (compression != 0u && !(compression == 3u && depth_ == 16u)))
        return Status::Fail(ErrorCode::kUnsupported);

    // Bound dimensions and depth before stride arithmetic. Check both the
    // declared file extent and the stream, including the final row's padding.
    width_ = static_cast<uint16_t>(w);
    height_ = static_cast<uint16_t>(h);
    stride_ = static_cast<uint16_t>(((w * depth_ + 31u) / 32u) * 4u);
    offset_ = le32(row_ + 10);
    const uint32_t size = le32(row_ + 2);
    const uint32_t headerEnd = 14u + dib;
    if (offset_ < headerEnd || offset_ > size || size > source.size() || stride_ * h > size - offset_)
        return Status::Fail(ErrorCode::kCorrupted);

    rgb565_ = false;
    if (depth_ <= 8u) {
        const uint32_t used = le32(row_ + 46);
        const uint32_t limit = 1u << depth_;
        if (used > limit) return Status::Fail(ErrorCode::kCorrupted);
        colors_ = static_cast<uint16_t>(used ? used : limit);
        if (4u * colors_ > offset_ - headerEnd) return Status::Fail(ErrorCode::kCorrupted);
        if (!source.readExact(headerEnd, row_, 4u * colors_)) return Status::Fail(ErrorCode::kIoError);
        for (uint16_t i = 0; i < colors_; ++i) {
            const uint8_t* p = row_ + 4u * i;
            palette_[i] = luma(p[2], p[1], p[0]);
        }
    } else if (compression == 3u) {
        if (offset_ < 66u) return Status::Fail(ErrorCode::kCorrupted);
        if (!source.readExact(54u, row_, 12u)) return Status::Fail(ErrorCode::kIoError);
        const uint32_t red = le32(row_), green = le32(row_ + 4);
        rgb565_ = red == 0xf800u && green == 0x07e0u;
        if (le32(row_ + 8) != 0x001fu || (!rgb565_ && !(red == 0x7c00u && green == 0x03e0u)))
            return Status::Fail(ErrorCode::kUnsupported);
    }

    thumbnail_.reset(width_, height_, area);
    rows_ = filled_ = 0;
    source_ = &source;
    return Status::Ok();
}

bool BmpPreview::decodeRow(uint16_t y) {
    const uint16_t cacheW = thumbnail_.width();
    for (uint16_t x = 0; x < cacheW; ++x) {
        const uint32_t sx = (2u * x + 1u) * width_ / (2u * cacheW);
        uint8_t gray;
        if (depth_ <= 8u) {
            const uint32_t bit = sx * depth_;
            const uint16_t index = (row_[bit / 8u] >> (8u - depth_ - (bit & 7u))) & ((1u << depth_) - 1u);
            if (index >= colors_) return false;
            gray = palette_[index];
        } else if (depth_ == 16u) {
            const uint16_t value = le16(row_ + sx * 2u);
            const uint8_t r = (value >> (rgb565_ ? 11 : 10)) & 31u;
            const uint8_t g = (value >> 5) & (rgb565_ ? 63u : 31u);
            gray = luma(r * 255u / 31u, g * 255u / (rgb565_ ? 63u : 31u), (value & 31u) * 255u / 31u);
        } else {
            const uint8_t* p = row_ + sx * 3u;
            gray = luma(p[2], p[1], p[0]);
        }
        thumbnail_.sample(x, y, gray);
    }
    return true;
}

Status BmpPreview::step(const core::TaskBudget& budget, core::TaskProgress& progress) {
    progress = {rows_, thumbnail_.height()};
    if (!source_ || !budget.maxUnits) return Status::Ok();
    const uint16_t y = topDown_ ? rows_ : thumbnail_.height() - 1u - rows_;
    const uint32_t sy = (2u * y + 1u) * height_ / (2u * thumbnail_.height());
    const uint32_t fileRow = topDown_ ? sy : height_ - 1u - sy;
    const uint32_t remaining = stride_ - filled_;
    const uint32_t count = budget.maxUnits < remaining ? budget.maxUnits : remaining;
    if (!source_->readExact(offset_ + fileRow * stride_ + filled_, row_ + filled_, count)) {
        cancel();
        return Status::Fail(ErrorCode::kIoError);
    }
    filled_ += count;
    if (filled_ < stride_) return Status::Ok();
    if (!decodeRow(y)) {
        cancel();
        return Status::Fail(ErrorCode::kCorrupted);
    }
    filled_ = 0;
    progress.done = ++rows_;
    if (rows_ == thumbnail_.height()) {
        source_ = nullptr;
        ready_ = true;
    }
    return Status::Ok();
}

void BmpPreview::draw(Canvas& canvas, core::Rect area) const {
    if (!ready_ || area.empty()) return;
    thumbnail_.draw(canvas, fitImage(width_, height_, area));
}

}  // namespace gfx
