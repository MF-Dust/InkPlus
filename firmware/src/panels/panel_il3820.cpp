#include "panel_il3820.h"

#include "boards/board_select.h"
#include "platform/platform_hal.h"
#include "progmem.h"

#if INKSLIP_TARGET_EMBEDDED && defined(INKSLIP_PANEL_IL3820)
#include <Arduino.h>
#include <SPI.h>

namespace panels {

namespace {

// Standard IL3820 / SSD1608 30-byte LUT waveforms for 2.9" GDEM029A01 (MIT / datasheet values).
static const uint8_t kLutFull[30] INKSLIP_PROGMEM = {
    0x50, 0xAA, 0x55, 0xAA, 0x11, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0xFF, 0xFF, 0x1F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

static const uint8_t kLutPartial[30] INKSLIP_PROGMEM = {
    0x10, 0x18, 0x18, 0x08, 0x18, 0x18, 0x08, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x13, 0x14, 0x44, 0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

constexpr uint32_t kEpdSpiHz = 4000000u;
constexpr uint32_t kPowerOffTimeoutMs = 1000u;
static_assert(board::kDisplayWidth == board::kPanelPhysicalHeight &&
              board::kDisplayHeight == board::kPanelPhysicalWidth &&
              board::kPanelPhysicalWidth % 8u == 0u, "IL3820 needs a transposed, byte-wide panel");

}  // namespace

bool PanelIl3820::resetHardware() {
    pinMode(board::kPinEpdRst, OUTPUT);
    pinMode(board::kPinEpdBusy, INPUT);
    digitalWrite(board::kPinEpdRst, HIGH);
    platform::delayMs(10u);
    digitalWrite(board::kPinEpdRst, LOW);
    platform::delayMs(10u);
    digitalWrite(board::kPinEpdRst, HIGH);
    platform::delayMs(10u);
    return waitBusy(1000u);
}

bool PanelIl3820::waitBusy(uint32_t timeoutMs) {
    const uint32_t start = platform::millisNow();
    while (digitalRead(board::kPinEpdBusy) == HIGH) {
        if ((platform::millisNow() - start) >= timeoutMs) {
            busyMs_ = platform::millisNow() - start;
            ++timeouts_;
            return false;
        }
        platform::delayMs(1u);
        platform::yieldCpu();
    }
    busyMs_ = platform::millisNow() - start;
    return true;
}

void PanelIl3820::sendCommand(uint8_t cmd) {
    SPI.beginTransaction(SPISettings(kEpdSpiHz, MSBFIRST, SPI_MODE0));
    digitalWrite(board::kPinEpdDc, LOW);
    digitalWrite(board::kPinEpdCs, LOW);
    SPI.transfer(cmd);
    digitalWrite(board::kPinEpdCs, HIGH);
    SPI.endTransaction();
}

void PanelIl3820::sendCmdU8(uint8_t cmd, uint8_t data) {
    sendCmdData(cmd, &data, 1u);
}

void PanelIl3820::sendCmdData(uint8_t cmd, const uint8_t* data, size_t len) {
    SPI.beginTransaction(SPISettings(kEpdSpiHz, MSBFIRST, SPI_MODE0));
    digitalWrite(board::kPinEpdCs, LOW);
    digitalWrite(board::kPinEpdDc, LOW);
    SPI.transfer(cmd);
    if (len > 0u) {
        digitalWrite(board::kPinEpdDc, HIGH);
        for (size_t i = 0; i < len; ++i) {
            SPI.transfer(data[i]);
        }
    }
    digitalWrite(board::kPinEpdCs, HIGH);
    SPI.endTransaction();
}

void PanelIl3820::sendDataPgm(const uint8_t* data, size_t len) {
    SPI.beginTransaction(SPISettings(kEpdSpiHz, MSBFIRST, SPI_MODE0));
    digitalWrite(board::kPinEpdDc, HIGH);
    digitalWrite(board::kPinEpdCs, LOW);
    for (size_t i = 0; i < len; ++i) {
        SPI.transfer(INKSLIP_PGM_READ_U8(data + i));
    }
    digitalWrite(board::kPinEpdCs, HIGH);
    SPI.endTransaction();
}

void PanelIl3820::loadLut(bool partial) {
    sendCommand(0x32u);
    sendDataPgm(partial ? kLutPartial : kLutFull, 30u);
}

bool PanelIl3820::initController(bool partial) {
    const bool updateBorder = !flag(kFlagInitialized) ||
                              flag(kFlagInverted) != flag(kFlagRequestedInverted);
    if (!flag(kFlagInitialized)) {
        if (!resetHardware()) return false;
        const uint8_t drvOut[3] = {
            static_cast<uint8_t>((board::kPanelPhysicalHeight - 1u) & 0xFFu),
            static_cast<uint8_t>(((board::kPanelPhysicalHeight - 1u) >> 8) & 0x01u),
            0x00u,
        };
        sendCmdData(0x01u, drvOut, sizeof(drvOut));  // Driver output control: 296 gates

        const uint8_t booster[3] = {0xD7u, 0xD6u, 0x9Du};
        sendCmdData(0x0Cu, booster, sizeof(booster));  // Booster soft start

        sendCmdU8(0x2Cu, 0xA8u);  // VCOM voltage
        sendCmdU8(0x3Au, 0x1Au);  // Dummy line period
        sendCmdU8(0x3Bu, 0x08u);  // Gate time
        sendCmdU8(0x11u, 0x03u);  // Data entry mode: X inc, Y inc
    }
    if (updateBorder) {
        // IL3820 3Ch, bits 1:0 select GS0->GS0 (dark) or GS1->GS1 (light).
        const bool inverted = flag(kFlagRequestedInverted);
        setFlag(kFlagInverted, inverted);
        sendCmdU8(0x3Cu, inverted ? 0x30u : 0x33u);
    }
    // Latch flip before writeRegion so pollComplete mirrors the exact same orientation.
    setFlag(kFlagFlipped, flag(kFlagRequestedFlipped));
    if (!flag(kFlagInitialized) || flag(kFlagLastPartial) != partial) {
        loadLut(partial);
        setFlag(kFlagInitialized, true);
        setFlag(kFlagLastPartial, partial);
    }
    return true;
}

void PanelIl3820::setRamWindow(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1) {
    const uint8_t xRange[2] = {static_cast<uint8_t>(x0 >> 3), static_cast<uint8_t>(x1 >> 3)};
    sendCmdData(0x44u, xRange, sizeof(xRange));  // Set RAM X address start/end (in bytes)

    const uint8_t yRange[4] = {
        static_cast<uint8_t>(y0 & 0xFFu), static_cast<uint8_t>((y0 >> 8) & 0x01u),
        static_cast<uint8_t>(y1 & 0xFFu), static_cast<uint8_t>((y1 >> 8) & 0x01u),
    };
    sendCmdData(0x45u, yRange, sizeof(yRange));  // Set RAM Y address start/end

    sendCmdU8(0x4Eu, xRange[0]);  // Set RAM X address counter
    sendCmdData(0x4Fu, yRange, 2u);  // Set RAM Y address counter
}

void PanelIl3820::writeRegion(const uint8_t* fb, uint16_t physX, uint16_t physY,
                              uint16_t physW, uint16_t physH) {
    if (physW == 0u || physH == 0u) return;
    setRamWindow(physX, physY, static_cast<uint16_t>(physX + physW - 1u),
                 static_cast<uint16_t>(physY + physH - 1u));

    sendCommand(0x24u);  // Write RAM
    const bool flipped = flag(kFlagFlipped);
    const uint8_t xorMask = flag(kFlagInverted) ? 0xFFu : 0x00u;
    constexpr size_t stride = (board::kDisplayWidth + 7u) / 8u;
    const std::ptrdiff_t step = flipped ? -static_cast<std::ptrdiff_t>(stride)
                                        : static_cast<std::ptrdiff_t>(stride);
    const uint16_t sy0 = flipped ? static_cast<uint16_t>(board::kDisplayHeight - 1u - physX)
                                 : physX;
#if !defined(INKSLIP_A7_SIM)
    // ESP8266 SPI reads whole words, including the last short transfer.
    alignas(uint32_t) uint8_t burst[64]{};
    uint8_t used = 0;
#endif

    SPI.beginTransaction(SPISettings(kEpdSpiHz, MSBFIRST, SPI_MODE0));
    digitalWrite(board::kPinEpdDc, HIGH);
    digitalWrite(board::kPinEpdCs, LOW);

    for (uint16_t dy = 0; dy < physH; ++dy) {
        const uint16_t py = static_cast<uint16_t>(physY + dy);
        // Canvas already rotates portrait into landscape RAM. The same
        // physical mapping gives 270 degrees landscape and 180 portrait;
        // flipped rotates the physical panel 180 degrees.
        const uint16_t sx = flipped ? py : static_cast<uint16_t>(board::kDisplayWidth - 1u - py);
        const uint8_t shift = 7u - (sx & 7u);
        std::ptrdiff_t src = static_cast<std::ptrdiff_t>(sy0) * static_cast<std::ptrdiff_t>(stride) +
                             static_cast<std::ptrdiff_t>(sx >> 3);
        for (uint16_t dx = 0; dx < physW; dx += 8) {
            uint8_t outByte = 0;
            for (uint8_t bit = 0; bit < 8u; ++bit) {
                outByte = static_cast<uint8_t>((outByte << 1) | ((fb[src] >> shift) & 1u));
                src += step;
            }
            const uint8_t packed = static_cast<uint8_t>(outByte ^ xorMask);
#if defined(INKSLIP_A7_SIM)
            // A7 sim/run.cjs captures only byte 0 (spi.memory[64]) per SPI transaction.
            SPI.transfer(packed);
#else
            burst[used++] = packed;
            if (used == sizeof(burst)) {
                SPI.writeBytes(burst, used);
                used = 0;
            }
#endif
        }
    }
#if !defined(INKSLIP_A7_SIM)
    if (used) SPI.writeBytes(burst, used);
#endif

    digitalWrite(board::kPinEpdCs, HIGH);
    SPI.endTransaction();
}

void PanelIl3820::startUpdate(bool partial) {
    sendCmdU8(0x22u, partial ? 0xC4u : 0xC7u);  // Display Update Control 2
    sendCommand(0x20u);  // Master Activation
    setFlag(kFlagBoosterActive, partial);
    refreshHeap_ = platform::freeHeapBytes();
}

bool PanelIl3820::init() {
    drivers::BusGuard guard(bus_, drivers::BusMode::kSpiEpd);
    if (!guard.acquired()) return false;
    return initController(false);
}

bool PanelIl3820::flush(const uint8_t* framebuffer, uint16_t width, uint16_t height,
                        bool portrait, core::RefreshMode mode, core::Rect dirty) {
    if (mode == core::RefreshMode::kNone) return true;
    if (!framebuffer || width != board::kDisplayWidth || height != board::kDisplayHeight) return false;
    if (flag(kFlagPending) && (!pollComplete() || flag(kFlagCompleteError))) return false;
    drivers::BusGuard guard(bus_, drivers::BusMode::kSpiEpd);
    if (!guard.acquired()) return false;

    const uint32_t start = platform::millisNow();
    const bool partial = mode != core::RefreshMode::kFullClean && flag(kFlagInitialized) &&
                         flag(kFlagInverted) == flag(kFlagRequestedInverted) &&
                         flag(kFlagFlipped) == flag(kFlagRequestedFlipped);
    if (!initController(partial)) return false;

    // Map logical dirty rect to 8px-aligned physical panel window (128x296) in both orientations.
    uint16_t px = 0, py = 0, pw = board::kPanelPhysicalWidth, ph = board::kPanelPhysicalHeight;
    if (partial && mode == core::RefreshMode::kPartialRect && !dirty.empty()) {
        if (!mapDirtyToPhysicalWindow(width, height,
                                      board::kPanelPhysicalWidth, board::kPanelPhysicalHeight,
                                      portrait, dirty, px, py, pw, ph, flag(kFlagFlipped))) {
            px = 0;
            py = 0;
            pw = board::kPanelPhysicalWidth;
            ph = board::kPanelPhysicalHeight;
        }
    }

    writeRegion(framebuffer, px, py, pw, ph);
    startUpdate(partial);
    // Release BusGuard immediately so GPIO0 (Middle Key) returns to INPUT_PULLUP
    // and loop() stays responsive during the 420-1720 ms e-ink BUSY waveform.
    pendingFb_ = framebuffer;
    pendingPx_ = px;
    pendingPy_ = py;
    pendingPw_ = pw;
    pendingPh_ = ph;
    pendingStartMs_ = start;
    pendingBusyStartMs_ = platform::millisNow();
    setFlag(kFlagCompleteError, false);
    setFlag(kFlagPending, true);
    return true;
}

void PanelIl3820::failPending(uint32_t now) {
    busyMs_ = now - pendingBusyStartMs_;
    ++timeouts_;
    setFlag(kFlagInitialized, false);
    setFlag(kFlagBoosterActive, false);
    setFlag(kFlagPending, false);
    pendingFb_ = nullptr;
    setFlag(kFlagCompleteError, true);
}

bool PanelIl3820::pollComplete() {
    if (!flag(kFlagPending)) return true;
    const uint32_t now = platform::millisNow();
    if (digitalRead(board::kPinEpdBusy) == HIGH) {
        if (now - pendingBusyStartMs_ < (pendingFb_ ? 4000u : kPowerOffTimeoutMs)) return false;
        failPending(now);
        return true;
    }
    if (!pendingFb_) {
        setFlag(kFlagPending, false);
        setFlag(kFlagBoosterActive, false);
        return true;
    }

    // BUSY went LOW: acquire SPI briefly to mirror the region into the second IL3820 RAM bank.
    drivers::BusGuard guard(bus_, drivers::BusMode::kSpiEpd);
    if (!guard.acquired()) {
        // Middle key may be held right now; retry safely on the next loop tick.
        if (now - pendingBusyStartMs_ < 6000u) return false;
        failPending(now);
        return true;
    }
    busyMs_ = now - pendingBusyStartMs_;
    writeRegion(pendingFb_, pendingPx_, pendingPy_, pendingPw_, pendingPh_);
    const uint32_t finished = platform::millisNow();
    lastFlushMs_ = finished - pendingStartMs_;
    lastCompleteMs_ = finished;
    setFlag(kFlagPending, false);
    pendingFb_ = nullptr;
    return true;
}

void PanelIl3820::tickIdle(uint32_t nowMs, bool lowPower) {
    if (flag(kFlagPending) || !flag(kFlagInitialized) || !flag(kFlagBoosterActive)) return;
    // The loop timestamp can predate this iteration's completed mirror.
    if (!lowPower && static_cast<int32_t>(nowMs - (lastCompleteMs_ + kIdlePowerOffMs)) < 0) return;
    startPowerOff();
}

void PanelIl3820::startPowerOff() {
    drivers::BusGuard guard(bus_, drivers::BusMode::kSpiEpd);
    if (!guard.acquired()) return;
    sendCmdU8(0x22u, 0x83u);
    sendCommand(0x20u);
    pendingBusyStartMs_ = platform::millisNow();
    setFlag(kFlagPending, true);  // Release shared pins before waiting for BUSY.
}

bool PanelIl3820::consumeCompleteError() {
    const bool err = flag(kFlagCompleteError);
    setFlag(kFlagCompleteError, false);
    return err;
}

bool PanelIl3820::waitIdle(uint32_t timeoutMs) {
    const uint32_t start = platform::millisNow();
    while (flag(kFlagPending)) {
        if (pollComplete()) break;
        if ((platform::millisNow() - start) >= timeoutMs) {
            failPending(platform::millisNow());
            break;
        }
        platform::delayMs(2u);
        platform::yieldCpu();
    }
    return !consumeCompleteError();
}

void PanelIl3820::powerOff() {
    if (!waitIdle() || !flag(kFlagInitialized) || !flag(kFlagBoosterActive)) return;
    startPowerOff();
    (void)waitIdle(kPowerOffTimeoutMs);
}

core::Status PanelIl3820::hibernate() {
    if (!waitIdle(4500u)) return core::Status::Fail(core::ErrorCode::kTimeout);
    drivers::BusGuard guard(bus_, drivers::BusMode::kSpiEpd);
    if (!guard.acquired()) return guard.status();
    if (!flag(kFlagInitialized)) return core::Status::Fail(core::ErrorCode::kIoError);
    if (!waitBusy(1000u)) {
        setFlag(kFlagInitialized, false);
        setFlag(kFlagBoosterActive, false);
        return core::Status::Fail(core::ErrorCode::kTimeout);
    }
    sendCmdU8(0x10u, 0x01u);
    setFlag(kFlagInitialized, false);
    setFlag(kFlagBoosterActive, false);
    return core::Status::Ok();
}

}  // namespace panels

#else

namespace panels {

bool PanelIl3820::init() { return false; }
bool PanelIl3820::flush(const uint8_t*, uint16_t, uint16_t, bool, core::RefreshMode, core::Rect) {
    return true;
}
bool PanelIl3820::pollComplete() { return true; }
bool PanelIl3820::consumeCompleteError() { return false; }
void PanelIl3820::tickIdle(uint32_t, bool) {}
bool PanelIl3820::waitIdle(uint32_t) { return true; }
void PanelIl3820::powerOff() {}
core::Status PanelIl3820::hibernate() { return core::Status::Ok(); }

}  // namespace panels

#endif
