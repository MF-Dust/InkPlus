#pragma once

#include "Arduino.h"
#include "pgmspace.h"
#include <array>

using IPAddress = std::array<uint8_t, 4>;
enum { WIFI_STA, WIFI_AP, WL_CONNECTED, ENC_TYPE_NONE, WIFI_OFF };
inline struct FakeWiFi {
    unsigned connections = 0;
    String ssid;
    String password;
    bool connected = false;
    bool apAvailable = true;
    void forceSleepWake() {}
    void persistent(bool) {}
    void mode(int) {}
    void begin(const char* name, const char* pass) {
        ++connections;
        ssid = name;
        password = pass;
    }
    void disconnect(bool) { connected = false; }
    int status() const { return connected ? WL_CONNECTED : 0; }
    IPAddress localIP() const { return {192, 168, 1, 42}; }
    IPAddress softAPIP() const { return {192, 168, 4, 1}; }
    bool softAP(const char*, const char*, int, int, int) { return apAvailable; }
    int scanNetworks(bool, bool) { return 0; }
    void scanDelete() {}
    String SSID(int) const { return {}; }
    int RSSI(int) const { return 0; }
    int channel(int) const { return 0; }
    int encryptionType(int) const { return ENC_TYPE_NONE; }
} WiFi;
