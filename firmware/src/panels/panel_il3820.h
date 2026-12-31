#pragma once

#include "drivers/bus_manager.h"
#include "interfaces.h"

namespace panels {

// Maps a logical dirty rectangle onto an 8px-aligned physical IL3820 window.
// Returns false when the mapped window is empty (caller falls back to full panel bounds).
inline bool mapDirtyToPhysicalWindow(uint16_t fbWidth, uint16_t fbHeight,
                                     uint16_t physWidth, uint16_t physHeight,
                                     bool portrait, core::Rect dirty,
                                     uint16_t& px, uint16_t& py, uint16_t& pw, uint16_t& ph) {
    if (dirty.empty() || fbWidth == 0u || fbHeight == 0u) return false;
    int32_t x0, x1, y0, y1;
    if (!portrait) {
        x0 = (dirty.y) & ~7;
        x1 = (dirty.bottom() + 7) & ~7;
        y0 = static_cast<int32_t>(fbWidth) - dirty.right();
        y1 = static_cast<int32_t>(fbWidth) - dirty.x;
    } else {
        // Canvas rotates logical (lx, ly) -> fb(ly, fbHeight-1-lx);
        // Panel writes physical (px, py) -> fb(fbWidth-1-py, px).
        // Combined: px = fbHeight-1-lx, py = fbWidth-1-ly.
        x0 = (static_cast<int32_t>(fbHeight) - dirty.right()) & ~7;
        x1 = (static_cast<int32_t>(fbHeight) - dirty.x + 7) & ~7;
        y0 = static_cast<int32_t>(fbWidth) - dirty.bottom();
        y1 = static_cast<int32_t>(fbWidth) - dirty.y;
    }
    if (x0 < 0) x0 = 0;
    if (x1 > static_cast<int32_t>(physWidth)) x1 = physWidth;
    if (y0 < 0) y0 = 0;
    if (y1 > static_cast<int32_t>(physHeight)) y1 = physHeight;
    if (x1 <= x0 || y1 <= y0) return false;
    px = static_cast<uint16_t>(x0);
    py = static_cast<uint16_t>(y0);
    pw = static_cast<uint16_t>(x1 - x0);
    ph = static_cast<uint16_t>(y1 - y0);
    return true;
}

// Pure MIT in-house IL3820 / SSD1608 e-paper driver for 2.9" 128x296 panels (ADR-0003).
// Encapsulates LUT waveforms, polarity-aware 0x3C border, rotation, 8px window alignment, and dual-RAM sync.
class PanelIl3820 final : public core::IPanel {
public:
    static constexpr uint32_t kIdlePowerOffMs = 2500u;

    explicit PanelIl3820(drivers::BusManager& bus) : bus_(bus) {}

    uint32_t refreshHeap() const { return refreshHeap_; }
    uint32_t lastFlushMs() const { return lastFlushMs_; }
    uint32_t busyMs() const { return busyMs_; }
    uint32_t timeouts() const { return timeouts_; }
    bool boosterActive() const { return boosterActive_; }
    bool init() override;
    bool flush(const uint8_t* framebuffer, uint16_t width, uint16_t height,
               bool portrait, core::RefreshMode mode, core::Rect dirty) override;
    bool isBusy() const override { return pending_; }
    bool pollComplete() override;
    bool consumeCompleteError() override;
    void tickIdle(uint32_t nowMs, bool lowPower = false) override;
    bool waitIdle(uint32_t timeoutMs = 4500u);
    void setInverted(bool inverted) override { requestedInverted_ = inverted; }
    void powerOff() override;
    core::Status hibernate() override;

private:
    bool resetHardware();
    bool waitBusy(uint32_t timeoutMs = 4000u);
    void sendCommand(uint8_t cmd);
    void sendCmdU8(uint8_t cmd, uint8_t data);
    void sendCmdData(uint8_t cmd, const uint8_t* data, size_t len);
    void sendDataPgm(const uint8_t* data, size_t len);
    void loadLut(bool partial);
    bool initController(bool partial);
    void setRamWindow(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1);
    void writeRegion(const uint8_t* fb, uint16_t physX, uint16_t physY, uint16_t physW, uint16_t physH);
    void startUpdate(bool partial);
    void startPowerOff();
    void failPending(uint32_t now);

    drivers::BusManager& bus_;
    uint32_t refreshHeap_ = 0;
    uint32_t lastFlushMs_ = 0;
    uint32_t busyMs_ = 0;
    uint32_t timeouts_ = 0;
    const uint8_t* pendingFb_ = nullptr;  // While pending, null denotes power-off (no RAM mirror).
    uint32_t pendingStartMs_ = 0;
    uint32_t pendingBusyStartMs_ = 0;
    uint32_t lastCompleteMs_ = 0;
    uint16_t pendingPx_ = 0;
    uint16_t pendingPy_ = 0;
    uint16_t pendingPw_ = 0;
    uint16_t pendingPh_ = 0;
    bool pending_ = false;
    bool completeError_ = false;
    bool initialized_ = false;
    bool requestedInverted_ = false;
    bool inverted_ = false; // Latched until pollComplete mirrors the submitted pixels.
    bool lastPartial_ = false;
    bool boosterActive_ = false;
};

}  // namespace panels
