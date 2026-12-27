#pragma once

#include "cooperative_task.h"
#include "interfaces.h"
#include "thumbnail.h"
#include "tjpgd/tjpgd.h"

namespace gfx {

// Borrows the input only while the cooperative task is active. The decoder
// holds pointers into this object, so it must stay in place in FilesWorkspace.
class JpegPreview final : public core::ICooperativeTask {
public:
    static constexpr size_t kMaxBytes = 600000u;
    static constexpr uint32_t kMaxMcus = 65536u;
    JpegPreview() = default;
    JpegPreview(const JpegPreview&) = delete;
    JpegPreview& operator=(const JpegPreview&) = delete;

    core::Status begin(const core::IReadStream& source, core::Rect area);
    const char* name() const override { return "JPEG"; }
    core::Status step(const core::TaskBudget& budget, core::TaskProgress& progress) override;
    bool isDone() const override { return source_ == nullptr; }
    void cancel() override { source_ = nullptr; ready_ = false; }
    bool ready() const { return ready_; }
    bool failed() const { return failed_; }
    void draw(Canvas& canvas, core::Rect area) const;

private:
    static size_t input(JDEC* decoder, uint8_t* buffer, size_t count);
    static int output(JDEC* decoder, void* bitmap, JRECT* rect);
    core::Status fail(JRESULT result);

    const core::IReadStream* source_ = nullptr;
    uint32_t cursor_ = 0, totalBlocks_ = 0, blocksDone_ = 0;
    bool ready_ = false, failed_ = false;
    JDEC decoder_{};
    alignas(int32_t) uint8_t pool_[TJPGD_WORKSPACE_SIZE]{};
    Thumbnail<1280> thumbnail_;
};

}  // namespace gfx
