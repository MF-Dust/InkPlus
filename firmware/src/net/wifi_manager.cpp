#include "net/wifi_manager.h"

#include <Arduino.h>

#include <cstdio>
#include <cstring>

#include "platform/platform_hal.h"
#include "progmem.h"

#include "net/network_transport.h"

namespace net {

namespace {

void formatIp(const IPAddress& ip, char* out, size_t cap) {
    snprintf_P(out, cap, PSTR("%u.%u.%u.%u"), static_cast<unsigned>(ip[0]), static_cast<unsigned>(ip[1]),
               static_cast<unsigned>(ip[2]), static_cast<unsigned>(ip[3]));
}

}  // namespace

void WifiManager::start(const char* ssid, const char* pass, uint32_t nowMs) {
    ip_[0] = '\0';
    staSsid_[0] = '\0';
    if (!ssid || ssid[0] == '\0') {
        wakeRadio();
        startAp();
        return;
    }
    std::snprintf(staSsid_, sizeof(staSsid_), "%s", ssid);
    startStation(ssid, pass ? pass : "");
    deadlineMs_ = nowMs + kStaTimeoutMs;
    mode_ = Mode::kStaConnecting;
}

bool WifiManager::tick(uint32_t nowMs) {
    if (mode_ == Mode::kSta && radio.status() != WL_CONNECTED) {
        ip_[0] = '\0';
        deadlineMs_ = nowMs + kStaTimeoutMs;
        mode_ = Mode::kStaConnecting;
        return true;
    }
    if (mode_ != Mode::kStaConnecting) return false;
    if (radio.status() == WL_CONNECTED) {
        formatIp(radio.localIP(), ip_, sizeof(ip_));
        mode_ = Mode::kSta;
        return true;
    }
    if (static_cast<int32_t>(nowMs - deadlineMs_) >= 0) {
        radio.disconnect(false);
        startAp();
        return true;
    }
    return false;
}

size_t WifiManager::scan(ScanNetwork* out, size_t maxNetworks) const {
    if (!out || maxNetworks == 0u || mode_ == Mode::kOff) return 0u;
    const size_t limit = maxNetworks < kMaxScanNetworks ? maxNetworks : kMaxScanNetworks;
    const int found = radio.scanNetworks(false, true);
    if (found <= 0) {
        radio.scanDelete();
        return 0u;
    }
    size_t count = 0u;
    for (int i = 0; i < found && count < limit; ++i) {
        const String ssid = radio.SSID(i);
        if (ssid.length() == 0u) continue;
        std::snprintf(out[count].ssid, sizeof(out[count].ssid), "%s", ssid.c_str());
        out[count].rssi = radio.RSSI(i);
        out[count].channel = static_cast<uint8_t>(radio.channel(i));
#if defined(FIRMWARE_TARGET_ESP8266)
        out[count].encrypted = radio.encryptionType(i) != ENC_TYPE_NONE;
#else
        out[count].encrypted = radio.encryptionType(i) != WIFI_AUTH_OPEN;
#endif
        ++count;
    }
    radio.scanDelete();
    return count;
}

void WifiManager::stop() {
    mode_ = Mode::kOff;
    staSsid_[0] = '\0';
    ip_[0] = '\0';
    std::memset(apPass_, 0, sizeof(apPass_));
#if defined(INKSLIP_A7_SIM)
    radio.disconnect(true);
#else
    platform::stopNetwork();
#endif
}

void WifiManager::startAp() {
    static const char kAlphabet[] INKSLIP_PROGMEM = "abcdefghjkmnpqrstuvwxyz23456789";  // no look-alikes
    constexpr uint32_t kAlphabetLen = sizeof(kAlphabet) - 1u;
    snprintf_P(apSsid_, sizeof(apSsid_), PSTR("InkSlip-%04X"),
               static_cast<unsigned>(platform::randomU32() & 0xFFFFu));
    for (size_t i = 0; i < 8u; ++i) {
        apPass_[i] = static_cast<char>(INKSLIP_PGM_READ_U8(&kAlphabet[platform::randomU32() % kAlphabetLen]));
    }
    apPass_[8] = '\0';

    radio.mode(WIFI_AP);
    if (radio.softAP(apSsid_, apPass_, 1, 0, 2)) {
        formatIp(radio.softAPIP(), ip_, sizeof(ip_));
        mode_ = Mode::kAp;
    } else {
        mode_ = Mode::kOff;  // surfaced to the caller as a failed start
    }
}

}  // namespace net
