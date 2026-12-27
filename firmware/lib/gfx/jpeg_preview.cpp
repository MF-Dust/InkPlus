#include "jpeg_preview.h"

namespace gfx {
namespace {

// Destination sample i takes the center of bin i in the scaled JPEG.
// Invert that mapping at each MCU boundary so adjacent blocks never overlap.
uint16_t firstSample(uint32_t start, uint16_t src, uint16_t dst) {
    return static_cast<uint16_t>((start * dst + (src - 1u) / 2u) / src);
}

uint16_t samplePosition(uint16_t i, uint16_t src, uint16_t dst) {
    return static_cast<uint16_t>(((2u * i + 1u) * src) / (2u * dst));
}

}  // namespace

core::Status JpegPreview::fail(JRESULT result) {
    cancel();
    failed_ = true;
    using core::ErrorCode;
    ErrorCode code = ErrorCode::kCorrupted;
    switch (result) {
        case JDR_MEM1:
        case JDR_MEM2: code = ErrorCode::kResourceExhausted; break;
        case JDR_FMT2:
        case JDR_FMT3: code = ErrorCode::kUnsupported; break;
        case JDR_INP: code = ErrorCode::kIoError; break;
        case JDR_PAR: code = ErrorCode::kInvalidArgument; break;
        default: break;
    }
    return core::Status::Fail(code, result);
}

core::Status JpegPreview::begin(const core::IReadStream& source, core::Rect area) {
    cancel();
    failed_ = false;
    cursor_ = totalBlocks_ = blocksDone_ = 0;
    if (area.empty()) return fail(JDR_PAR);
    if (source.size() < 4u) return fail(JDR_FMT1);
    if (source.size() > kMaxBytes) return fail(JDR_FMT3);

    source_ = &source;
    const JRESULT prepared = jd_prepare(&decoder_, input, pool_, sizeof(pool_), this);
    if (prepared != JDR_OK || failed_) return fail(failed_ ? JDR_INP : prepared);

    const uint32_t mx = decoder_.msx * 8u, my = decoder_.msy * 8u;
    totalBlocks_ = ((decoder_.width + mx - 1u) / mx) * ((decoder_.height + my - 1u) / my);
    if (totalBlocks_ > kMaxMcus) return fail(JDR_FMT3);

    thumbnail_.reset(decoder_.width, decoder_.height, area);
    uint8_t scale = 0;
    while (scale < 3 && (decoder_.width >> (scale + 1)) >= thumbnail_.width() &&
           (decoder_.height >> (scale + 1)) >= thumbnail_.height()) ++scale;
    const JRESULT started = jd_decomp_begin(&decoder_, output, scale);
    return started == JDR_OK ? core::Status::Ok() : fail(started);
}

size_t JpegPreview::input(JDEC* decoder, uint8_t* buffer, size_t count) {
    auto& self = *static_cast<JpegPreview*>(decoder->device);
    const uint32_t size = self.source_->size();
    if (self.cursor_ >= size || self.failed_) return 0;
    if (count > size - self.cursor_) count = size - self.cursor_;
    // A null buffer skips metadata without performing any file I/O.
    if (buffer && !self.source_->readExact(self.cursor_, buffer, count)) {
        self.failed_ = true;
        return 0;
    }
    self.cursor_ += count;
    return count;
}

int JpegPreview::output(JDEC* decoder, void* bitmap, JRECT* rect) {
    auto& thumb = static_cast<JpegPreview*>(decoder->device)->thumbnail_;
    const auto* pixels = static_cast<const uint8_t*>(bitmap);
    const uint16_t w = decoder->width >> decoder->scale, h = decoder->height >> decoder->scale;
    if (rect->right >= w || rect->bottom >= h || rect->left > rect->right || rect->top > rect->bottom)
        return 0;
    const uint16_t stride = rect->right + 1u - rect->left;
    const uint16_t x0 = firstSample(rect->left, w, thumb.width());
    const uint16_t x1 = firstSample(rect->right + 1u, w, thumb.width());
    const uint16_t y0 = firstSample(rect->top, h, thumb.height());
    const uint16_t y1 = firstSample(rect->bottom + 1u, h, thumb.height());
    for (uint16_t y = y0; y < y1; ++y) {
        const uint16_t row = (samplePosition(y, h, thumb.height()) - rect->top) * stride;
        for (uint16_t x = x0; x < x1; ++x) {
            const uint16_t col = samplePosition(x, w, thumb.width()) - rect->left;
            thumb.sample(x, y, pixels[row + col]);
        }
    }
    return 1;
}

core::Status JpegPreview::step(const core::TaskBudget& budget, core::TaskProgress& progress) {
    progress = {blocksDone_, totalBlocks_};
    if (!source_ || !budget.maxUnits) return core::Status::Ok();
    const JRESULT result = jd_decomp_step(&decoder_);
    if (result != JDR_OK) return fail(result);
    progress.done = ++blocksDone_;
    if (!decoder_.decomp_active) {
        // In the byte-at-a-time decoder dctr excludes the current entropy
        // byte. TJpgDec itself stops after the last MCU, even if EOI is missing.
        static_assert(JD_FASTDECODE == 0 && JD_FORMAT == 2, "Expected byte decoder with grayscale output");
        uint8_t marker[2];
        const uint32_t offset = cursor_ - decoder_.dctr;
        if (offset + sizeof(marker) > source_->size()) return fail(JDR_FMT1);
        if (!source_->readExact(offset, marker, sizeof(marker))) return fail(JDR_INP);
        if (marker[0] != 0xff || marker[1] != 0xd9) return fail(JDR_FMT1);
        source_ = nullptr;
        ready_ = true;
    }
    return core::Status::Ok();
}

void JpegPreview::draw(Canvas& canvas, core::Rect area) const {
    if (ready_) thumbnail_.draw(canvas, fitImage(decoder_.width, decoder_.height, area));
}

}  // namespace gfx
