#include "sensor_driver.h"

#include "boards/board_select.h"
#include "platform/platform_hal.h"

#if INKSLIP_TARGET_EMBEDDED
#include <Arduino.h>
#include <Wire.h>

namespace drivers {

namespace {
// These helpers borrow the caller's single RTC BusGuard, including readback.
bool readRegisters(uint8_t (&regs)[16], uint8_t& i2cErr) {
    i2cErr = 0u;
    Wire.beginTransmission(board::kI2cAddrRtc);
    Wire.write(static_cast<uint8_t>(0));
    int txErr = Wire.endTransmission(false);
    if (txErr != 0) {
        // Fallback to STOP + START for BL/RX-8025T variants that NACK repeated start.
        Wire.beginTransmission(board::kI2cAddrRtc);
        Wire.write(static_cast<uint8_t>(0));
        txErr = Wire.endTransmission(true);
        if (txErr != 0) {
            i2cErr = static_cast<uint8_t>(txErr);
            return false;
        }
    }
    const int got = Wire.requestFrom(board::kI2cAddrRtc, static_cast<uint8_t>(sizeof(regs)));
    if (got != static_cast<int>(sizeof(regs))) {
        i2cErr = static_cast<uint8_t>(0x80u | (got >= 0 && got < 128 ? got : 0x7Fu));
        return false;
    }
    for (auto& b : regs) b = static_cast<uint8_t>(Wire.read());
    return true;
}

bool writeRegisters(uint8_t address, const uint8_t* bytes, size_t count) {
    Wire.beginTransmission(board::kI2cAddrRtc);
    Wire.write(address);
    for (size_t i = 0; i < count; ++i) Wire.write(bytes[i]);
    return Wire.endTransmission() == 0;
}

telemetry::RtcDiag readMarkedUtc(telemetry::DateTime& outUtc) {
    uint8_t regs[16]{};
    telemetry::RtcDiag diag{};
    if (!readRegisters(regs, diag.i2cError)) {
        diag.status = telemetry::RtcStatus::Io;
        return diag;
    }
    diag.marker = regs[7];
    diag.flags = regs[14];
    diag.control = regs[15];
    const auto sample = telemetry::decodeMarkedRtc(regs);
    diag.status = sample.status;
    if (sample.status == telemetry::RtcStatus::Ok) {
        outUtc = sample.time;
    }
    return diag;
}
}  // namespace

telemetry::RtcDiag SensorDriver::readRtcDiag(telemetry::DateTime& outUtc) const {
    if constexpr (!board::kHasRtc) return {telemetry::RtcStatus::Io, 0u, 0u, 0u, 0u};
    telemetry::RtcDiag diag{telemetry::RtcStatus::Io, 0u, 0u, 0u, 0u};
    for (uint8_t attempt = 0u; attempt < 3u; ++attempt) {
        {
            BusGuard guard(bus_, BusMode::kI2cRtc, true);
            if (!guard.acquired()) {
                diag = {telemetry::RtcStatus::BusBusy, 0u, 0u, 0u, 0u};
            } else {
                diag = readMarkedUtc(outUtc);
            }
        }
        if (diag.status != telemetry::RtcStatus::Io &&
            diag.status != telemetry::RtcStatus::BusBusy) {
            return diag;
        }
        if (attempt + 1u < 3u) platform::delayMs(2u);
    }
    return diag;
}

bool SensorDriver::readRtcUtc(telemetry::DateTime& outUtc) const {
    return readRtcDiag(outUtc).status == telemetry::RtcStatus::Ok;
}

bool SensorDriver::writeRtcUtc(const telemetry::DateTime& utc, uint8_t* failStepOut) {
    auto fail = [&](uint8_t step) {
        if (failStepOut) *failStepOut = step;
        return false;
    };
    if (failStepOut) *failStepOut = 0u;
    if constexpr (!board::kHasRtc) return fail(1u);
    if (!utc.valid()) return fail(1u);
    BusGuard guard(bus_, BusMode::kI2cRtc, true);
    if (!guard.acquired()) return fail(1u);

    uint8_t regs[16]{};
    uint8_t i2cErr = 0u;
    if (!readRegisters(regs, i2cErr)) return fail(2u);
    const bool lostPower = (regs[14] & 0x02u) != 0;
    const uint8_t zero = 0;
    // Invalidate the marker first so a short write cannot publish a mixed date.
    if (!writeRegisters(7, &zero, 1)) return fail(3u);
    if (lostPower) {
        // 08..0D: disable alarms, reset timer and extension (TEST/TE off).
        const uint8_t defaults[] = {0x80, 0x80, 0x80, 0, 0, 0};
        if (!writeRegisters(8, defaults, sizeof(defaults))) return fail(4u);
    }
    if (lostPower || (regs[15] & 1u)) {
        // Default temperature compensation, interrupts disabled, RESET released.
        const uint8_t control = 0x40;
        if (!writeRegisters(15, &control, 1)) return fail(5u);
    }
    uint8_t calendar[8];
    telemetry::encodeRtc(utc, calendar);
    if (!writeRegisters(0, calendar, 7)) return fail(6u);
    if (lostPower && !writeRegisters(14, &zero, 1)) return fail(7u);
    if (!writeRegisters(7, &calendar[7], 1)) return fail(8u);
    telemetry::DateTime actual{};
    const auto diag = readMarkedUtc(actual);
    if (!telemetry::matchesWrite(utc, {actual, diag.status})) return fail(9u);
    return true;
}

bool SensorDriver::readIndoor(float& tempC, float& humiPct) const {
    if constexpr (!board::kHasSht30) return false;
    BusGuard guard(bus_, BusMode::kI2cSht, true);
    if (!guard.acquired()) return false;

    const uint8_t addrs[2] = {board::kI2cAddrSht30, board::kI2cAddrSht30Alt};
    for (uint8_t addr : addrs) {
        Wire.beginTransmission(addr);
        Wire.write(static_cast<uint8_t>(0x24u));  // Single shot high repeatability, no clock stretching
        Wire.write(static_cast<uint8_t>(0x00u));
        if (Wire.endTransmission() != 0) continue;

        platform::delayMs(16u);
        uint8_t frame[6]{};
        if (Wire.requestFrom(addr, static_cast<uint8_t>(6u)) != 6u) continue;
        for (uint8_t& b : frame) b = Wire.read();

        const auto env = telemetry::decodeSht(frame);
        if (env.valid) {
            tempC = env.tempC;
            humiPct = env.humiPct;
            return true;
        }
    }
    return false;
}

bool SensorDriver::readBatteryVolts(float& volts) const {
    if constexpr (!board::kHasBatteryAdc) return false;
    BusGuard guard(bus_, BusMode::kAdcBattery, true);
    if (!guard.acquired()) return false;
    volts = platform::readBatteryVolts();
    return volts > 0.5f;
}

}  // namespace drivers
#endif
