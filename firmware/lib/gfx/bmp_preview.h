#pragma once

#include "thumbnail.h"
#include "cooperative_task.h"
#include "interfaces.h"

namespace gfx {

// Disposable, MSB-first thumbnail in FilesWorkspace. Only a finished image can
// be drawn, so clipped repaints never block on storage or expose partial rows.
class BmpPreview final : public core::ICooperativeTask {
public:
    // Reads the fixed header and at most one palette. Borrows source until
    // completion or cancellation. Call cancel before closing an active source.
    core::Status begin(const core::IReadStream& source, core::Rect area);
    const char* name() const override { return "BMP"; }
    core::Status step(const core::TaskBudget& budget, core::TaskProgress& progress) override;
    bool isDone() const override { return source_ == nullptr; }
    void cancel() override { source_ = nullptr; ready_ = false; }
    bool ready() const { return ready_; }
    void draw(Canvas& canvas, core::Rect area) const;

private:
    static constexpr uint16_t kMaxSide = 500u;
    static constexpr size_t kCacheBytes = 2500u;
    bool decodeRow(uint16_t y);

    const core::IReadStream* source_ = nullptr;
    uint32_t offset_ = 0;
    uint16_t width_ = 0, height_ = 0, stride_ = 0;
    uint16_t rows_ = 0, filled_ = 0;
    uint16_t depth_ = 0, colors_ = 0;
    bool topDown_ = false, rgb565_ = false, ready_ = false;
    uint8_t palette_[256]{};
    uint8_t row_[((kMaxSide * 3u + 3u) / 4u) * 4u]{};
    static_assert(sizeof(row_) >= 4u * sizeof(palette_), "BMP palette must fit the row buffer");
    Thumbnail<kCacheBytes> thumbnail_;
};

}  // namespace gfx
