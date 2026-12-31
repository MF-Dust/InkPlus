#pragma once

#include <cstdint>
#include "types.h"

namespace compositor {

// Aligns damage rectangles to 8px e-paper byte boundaries and decides Partial vs FullClean waveform.
// Uses quarter-page area weighting so small focus/bar/dialog updates do not trigger jarring full flashes
// after only a handful of moves, while full-page turns still clean ghosting on schedule.
class RefreshScheduler {
public:
    static constexpr uint16_t kQuarterUnitsPerPage = 4u;

    void setFullCleanInterval(uint16_t everyNPartials) {
        fullCleanEvery_ = everyNPartials > 0u ? everyNPartials : 1u;
    }

    uint16_t fullCleanInterval() const { return fullCleanEvery_ > 0u ? fullCleanEvery_ : 10u; }
    uint16_t partialCount() const { return static_cast<uint16_t>(partialQuarterPages_ / kQuarterUnitsPerPage); }
    void setPartialCount(uint16_t count) {
        partialQuarterPages_ = static_cast<uint16_t>(count * kQuarterUnitsPerPage);
    }
    uint16_t partialWeight() const { return partialQuarterPages_; }
    void setPartialWeight(uint16_t quarterPages) { partialQuarterPages_ = quarterPages; }
    void resetPartialCount() { partialQuarterPages_ = 0u; }
    void setPeriodicFullCleanEnabled(bool enabled) {
        if (periodicFullCleanEnabled_ != enabled) {
            periodicFullCleanEnabled_ = enabled;
            partialQuarterPages_ = 0u;
        }
    }
    bool periodicFullCleanEnabled() const { return periodicFullCleanEnabled_; }

    static core::Rect alignTo8(core::Rect dirty, core::Rect viewport) {
        core::Rect r = dirty.intersect(viewport);
        if (r.empty()) return {};
        const int16_t x0 = static_cast<int16_t>(r.x & ~7);
        const int16_t x1 = static_cast<int16_t>((r.right() + 7) & ~7);
        const int16_t y0 = static_cast<int16_t>(r.y & ~7);
        const int16_t y1 = static_cast<int16_t>((r.bottom() + 7) & ~7);
        const int16_t cx1 = x1 < viewport.right() ? x1 : viewport.right();
        const int16_t cy1 = y1 < viewport.bottom() ? y1 : viewport.bottom();
        return {x0, y0, static_cast<int16_t>(cx1 - x0), static_cast<int16_t>(cy1 - y0)};
    }

    core::RefreshMode plan(core::Rect& dirtyInOut, core::Rect viewport, bool forceFullClean) {
        dirtyInOut = forceFullClean ? viewport : alignTo8(dirtyInOut, viewport);
        return planAligned(dirtyInOut, viewport, forceFullClean);
    }

    // Called only after compositing confirms a visible change or an explicit clean.
    core::RefreshMode planAligned(core::Rect& dirtyInOut, core::Rect viewport, bool forceFullClean) {
        if (dirtyInOut.empty()) return core::RefreshMode::kNone;
        if (forceFullClean) {
            dirtyInOut = viewport;
            partialQuarterPages_ = 0u;
            return core::RefreshMode::kFullClean;
        }
        if (periodicFullCleanEnabled_) {
            const uint32_t damageArea =
                static_cast<uint32_t>(dirtyInOut.w) * static_cast<uint32_t>(dirtyInOut.h);
            const uint32_t vpArea =
                static_cast<uint32_t>(viewport.w) * static_cast<uint32_t>(viewport.h);
            const uint16_t weight =
                (vpArea > 0u && damageArea * 5u >= vpArea * 2u) ? kQuarterUnitsPerPage : 1u;
            const uint32_t next = static_cast<uint32_t>(partialQuarterPages_) + weight;
            const uint32_t limit = static_cast<uint32_t>(fullCleanInterval()) * kQuarterUnitsPerPage;
            if (next >= limit) {
                partialQuarterPages_ = 0u;
                dirtyInOut = viewport;
                return core::RefreshMode::kFullClean;
            }
            partialQuarterPages_ = static_cast<uint16_t>(next);
        }
        return core::RefreshMode::kPartialRect;
    }

private:
    uint16_t fullCleanEvery_ = 0u;        // 0 == default 10 partials (keeps static instances in .bss)
    uint16_t partialQuarterPages_ = 0u;   // Accumulated area weight in 1/4-page units
    bool periodicFullCleanEnabled_ = true;
};

}  // namespace compositor
