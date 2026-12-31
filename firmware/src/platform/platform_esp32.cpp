#include "platform_hal.h"

#if INKSLIP_TARGET_ESP32_FAMILY
#include <Arduino.h>
#include <SPI.h>
#include <WiFi.h>
#include <Wire.h>
#include <esp_random.h>
#include <esp_sleep.h>
#include <cstdio>
#include "diagnostics.h"

namespace platform {

void earlyInit() {
    WiFi.persistent(false);
    WiFi.mode(WIFI_OFF);
}

void initSerial(uint32_t baud, bool /*txOnly*/) {
    Serial.begin(baud);
}

void setCpuLowPower(bool lowPower) {
    setCpuFrequencyMhz(lowPower ? 80 : 160);
}

void stopNetwork() {
    WiFi.disconnect(true, false);
    WiFi.mode(WIFI_OFF);
}

void deepSleepForever() {
    stopNetwork();
    esp_deep_sleep_start();
}

uint8_t resetReasonCode() {
    switch (esp_reset_reason()) {
        case ESP_RST_POWERON: return 1u;     // kPowerOn
        case ESP_RST_DEEPSLEEP: return 2u;   // kDeepSleepWake
        case ESP_RST_SW: return 3u;          // kSoftwareReset
        case ESP_RST_INT_WDT:
        case ESP_RST_TASK_WDT:
        case ESP_RST_WDT: return 4u;         // kWatchdog
        case ESP_RST_PANIC: return 5u;       // kException
        case ESP_RST_EXT: return 6u;         // kExternalReset
        default: return 0u;
    }
}

void spiBegin(int8_t sck, int8_t miso, int8_t mosi, int8_t ss) {
    if constexpr (board::kHasDisplayPanel || board::kHasSdSlot) SPI.begin(sck, miso, mosi, ss);
}

void spiEnd() {
    if constexpr (board::kHasDisplayPanel || board::kHasSdSlot) SPI.end();
}

void i2cBegin(int8_t sda, int8_t scl, uint32_t hz) {
    if constexpr (board::kHasRtc || board::kHasSht30) Wire.begin(sda, scl, hz);
}

void i2cEnd() {
    if constexpr (board::kHasRtc || board::kHasSht30) Wire.end();
}

float readBatteryVolts() {
    if constexpr (board::kPinBatteryAdc >= 0) {
        const uint32_t mv = analogReadMilliVolts(board::kPinBatteryAdc);
        return (static_cast<float>(mv) / 1000.0f) * board::kBatteryDividerScale;
    }
    return 0.0f;
}

uint32_t randomU32() {
    return esp_random();
}

uint32_t maxFreeBlockBytes() {
    return ESP.getMaxAllocHeap();
}

uint32_t freeStackBytes() {
    return static_cast<uint32_t>(uxTaskGetStackHighWaterMark(nullptr) * sizeof(StackType_t));
}

void fillBoardInfo(::runtime::BoardInfo& out) {
    static char s_built[20];
    static char s_mcu[24];
    std::snprintf(s_built, sizeof(s_built), "%.6s %s", __DATE__, __TIME__);
    std::snprintf(s_mcu, sizeof(s_mcu), "%s", ESP.getChipModel());
    out.boardName = board::kBoardName;
    out.mcuName = s_mcu;
    out.panelDriver = "None";
    out.buildTime = s_built;
    out.flashBytes = ESP.getFlashChipSize();
    out.flashSpeedHz = ESP.getFlashChipSpeed();
    out.cpuFreqMhz = static_cast<uint16_t>(getCpuFrequencyMhz());
    out.panelWidth = board::kDisplayWidth;
    out.panelHeight = board::kDisplayHeight;
    out.panelPhysWidth = board::kPanelPhysicalWidth;
    out.panelPhysHeight = board::kPanelPhysicalHeight;
    out.hwFeatures = static_cast<uint8_t>(
        (board::kHasSdSlot ? static_cast<uint8_t>(runtime::kHwSdSlot) : 0u) |
        (board::kHasRtc ? static_cast<uint8_t>(runtime::kHwRtc) : 0u) |
        (board::kHasSht30 ? static_cast<uint8_t>(runtime::kHwTempHumi) : 0u) |
        (board::kHasBatteryAdc ? static_cast<uint8_t>(runtime::kHwBatteryAdc) : 0u));
}

}  // namespace platform
#endif
