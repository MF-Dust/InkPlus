#include "compositor.h"

namespace compositor {

namespace {

// Zero-extra-buffer 32-bit FNV-1a hash over the physical framebuffer bytes intersecting damage.
uint32_t hashDamageRegion(const gfx::Canvas& canvas, core::Rect damage) {
    const uint8_t* buf = canvas.data();
    if (!buf || damage.empty()) return 0u;
    const uint16_t physW = canvas.physWidth();
    const uint16_t physH = canvas.physHeight();
    const uint16_t rowBytes = static_cast<uint16_t>((physW + 7u) / 8u);
    int16_t py0, py1, px0, px1;
    if (!canvas.isPortrait()) {
        py0 = damage.y < 0 ? 0 : damage.y;
        py1 = damage.bottom() > static_cast<int16_t>(physH) ? static_cast<int16_t>(physH) : damage.bottom();
        px0 = damage.x < 0 ? 0 : damage.x;
        px1 = damage.right() > static_cast<int16_t>(physW) ? static_cast<int16_t>(physW) : damage.right();
    } else {
        py0 = static_cast<int16_t>(physH - damage.right());
        py1 = static_cast<int16_t>(physH - damage.x);
        px0 = damage.y < 0 ? 0 : damage.y;
        px1 = damage.bottom() > static_cast<int16_t>(physW) ? static_cast<int16_t>(physW) : damage.bottom();
        if (py0 < 0) py0 = 0;
        if (py1 > static_cast<int16_t>(physH)) py1 = static_cast<int16_t>(physH);
    }
    if (py1 <= py0 || px1 <= px0) return 0u;
    const uint16_t b0 = static_cast<uint16_t>(px0 >> 3);
    const uint16_t b1 = static_cast<uint16_t>((px1 - 1) >> 3);
    uint32_t h = 2166136261u;
    for (int16_t py = py0; py < py1; ++py) {
        const uint8_t* row = buf + static_cast<size_t>(py) * rowBytes;
        for (uint16_t b = b0; b <= b1; ++b) {
            h ^= row[b];
            h *= 16777619u;
        }
    }
    return h;
}

}  // namespace

void Compositor::setViewport(core::Rect viewport) {
    if (viewport_ != viewport) {
        viewport_ = viewport;
        lastMode_ = core::RefreshMode::kNone;
        invalidateFull(false);
    }
}

void Compositor::setScreen(ILayer* screen, bool fullRefresh) {
    screen_ = screen;
    invalidateFull(fullRefresh);
}

void Compositor::setSystemBarEnabled(bool enabled) {
    if (systemBar_.visible() == enabled) return;
    systemBar_.setEnabled(enabled);
    invalidate(systemBar_.bounds(viewport_));
}

void Compositor::updateSystemBar(const SystemBarState& state) {
    const auto damage = systemBar_.setState(state, viewport_);
    if (systemBar_.visible() && !damage.empty()) invalidate(damage);
}

void Compositor::setOverlay(IOverlay* overlay) {
    if (overlay_ == overlay) return;
    if (!lastOverlayBounds_.empty()) {
        invalidate(lastOverlayBounds_);
        lastOverlayBounds_ = {};
    }
    overlay_ = overlay;
    if (overlay_ && overlay_->visible()) {
        lastOverlayBounds_ = overlay_->bounds(viewport_);
        invalidate(lastOverlayBounds_);
    }
}

void Compositor::showToast(const char* message, uint32_t nowMs, uint16_t durationMs) {
    if (!lastToastBounds_.empty()) {
        invalidate(lastToastBounds_);
    }
    toast_.show(message, nowMs, durationMs);
    lastToastBounds_ = toast_.visible() ? toast_.bounds(viewport_) : core::Rect{};
    if (!lastToastBounds_.empty()) {
        invalidate(lastToastBounds_);
    }
}

void Compositor::dismissToast() {
    if (!toast_.visible()) return;
    toast_.clear();
    if (!lastToastBounds_.empty()) {
        invalidate(lastToastBounds_);
        lastToastBounds_ = {};
    }
}

void Compositor::tick(uint32_t nowMs) {
    if (toast_.tick(nowMs)) {
        if (!lastToastBounds_.empty()) {
            invalidate(lastToastBounds_);
            lastToastBounds_ = {};
        }
    }
}

void Compositor::invalidate(core::Rect rect) {
    const core::Rect clamped = rect.intersect(viewport_);
    if (!clamped.empty()) {
        dirty_ = dirty_.unite(clamped);
    }
}

void Compositor::invalidateFull(bool forceFullClean) {
    dirty_ = viewport_;
    if (forceFullClean) forceFullClean_ = true;
}

core::Rect Compositor::contentRect() const {
    const int16_t barH = SystemBar::heightFor(viewport_);
    if (!systemBar_.visible() || viewport_.h <= barH) {
        return viewport_;
    }
    return {viewport_.x, static_cast<int16_t>(viewport_.y + barH),
            viewport_.w, static_cast<int16_t>(viewport_.h - barH)};
}

core::RefreshMode Compositor::commit(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                                     core::IPanel& panel, bool portrait) {
    if (viewport_.empty()) {
        viewport_ = canvas.bounds();
    }

    // Respect framebuffer ownership while hardware panel is still busy transferring/refreshing.
    // Poll even when no new damage is pending so async dual-RAM sync completes promptly.
    if (panel.isBusy()) {
        if (!panel.pollComplete()) {
            return core::RefreshMode::kNone;
        }
        if (panel.consumeCompleteError()) {
            if (pendingAsync_) {
                scheduler_.setPartialWeight(submittedPartialWeight_);
            }
            // After an asynchronous timeout neither controller RAM is trustworthy.
            // Repair the current viewport, even if it rotated while BUSY.
            invalidateFull(true);
            lastMode_ = core::RefreshMode::kNone;
            pendingAsync_ = false;
            ++flushFailureCount_;
            lastFlushStatus_ = core::Status::Fail(core::ErrorCode::kTimeout);
            return core::RefreshMode::kNone;
        }
        pendingAsync_ = false;
    }

    if (dirty_.empty() && !forceFullClean_) {
        return core::RefreshMode::kNone;
    }

    const core::Rect prevDirty = dirty_;
    const bool prevForceFull = forceFullClean_;
    const uint16_t prevPartialWeight = scheduler_.partialWeight();

    core::Rect damage = prevForceFull ? viewport_ : RefreshScheduler::alignTo8(prevDirty, viewport_);
    dirty_ = {};
    forceFullClean_ = false;
    if (damage.empty()) {
        return core::RefreshMode::kNone;
    }

    // Track current overlay & toast rects so subsequent dismissal repairs the exact area.
    const bool showOverlay = overlay_ && overlay_->visible();
    if (showOverlay) lastOverlayBounds_ = overlay_->bounds(viewport_);
    if (toast_.visible()) {
        lastToastBounds_ = toast_.bounds(viewport_);
    }

    const bool checkDiff = !prevForceFull && lastMode_ != core::RefreshMode::kNone;
    const uint32_t beforeHash = checkDiff ? hashDamageRegion(canvas, damage) : 0u;

    // Test the aligned damage. Even one exposed strip needs the lower layers.
    const bool covered = showOverlay && overlay_->opaque() && lastOverlayBounds_.intersect(damage) == damage;
    canvas.setClip(damage);
    // Bottom-up Z-Order composition: L0 Screen -> L1 SystemBar -> L2 Overlay -> L3 Toast.
    if (!covered) {
        const auto bar = systemBar_.visible() ? systemBar_.bounds(viewport_).intersect(damage) : core::Rect{};
        if (bar != damage) {
            canvas.fillRect(damage, false);
            if (screen_ && screen_->visible() && screen_->bounds(viewport_).intersects(damage)) {
                screen_->render(canvas, font, viewport_, damage);
            }
        }
        if (!bar.empty()) {
            systemBar_.render(canvas, font, viewport_, damage);
        }
    }
    if (showOverlay && lastOverlayBounds_.intersects(damage)) {
        overlay_->render(canvas, font, viewport_, damage);
    }
    if (toast_.visible() && toast_.bounds(viewport_).intersects(damage)) {
        toast_.render(canvas, font, viewport_, damage);
    }

    canvas.resetClip();

    if (checkDiff && hashDamageRegion(canvas, damage) == beforeHash) {
        // Nothing in the damaged region changed visually; skip physical refresh and weight accumulation.
        lastFlushStatus_ = core::Status::Ok();
        return core::RefreshMode::kNone;
    }

    // A periodic clean can send the whole framebuffer without redrawing unchanged layers.
    const auto mode = scheduler_.planAligned(damage, viewport_, prevForceFull);
    if (!panel.flush(canvas.data(), canvas.physWidth(), canvas.physHeight(), portrait, mode, damage)) {
        // Preserve pending damage and scheduler state when panel submission/timeout fails (ADR-0015).
        dirty_ = dirty_.unite(prevDirty);
        forceFullClean_ = forceFullClean_ || prevForceFull;
        scheduler_.setPartialWeight(prevPartialWeight);
        lastMode_ = core::RefreshMode::kNone;
        pendingAsync_ = false;
        ++flushFailureCount_;
        lastFlushStatus_ = core::Status::Fail(core::ErrorCode::kTimeout);
        return core::RefreshMode::kNone;
    }
    lastMode_ = mode;
    if (panel.isBusy()) {
        pendingAsync_ = true;
        submittedPartialWeight_ = prevPartialWeight;
    } else {
        pendingAsync_ = false;
    }
    lastFlushStatus_ = core::Status::Ok();
    if (mode == core::RefreshMode::kFullClean) {
        ++fullRefreshCount_;
    } else {
        ++partialRefreshCount_;
    }
    return mode;
}

}  // namespace compositor
