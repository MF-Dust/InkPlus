#pragma once

#include "Arduino.h"
#include "pgmspace.h"
#include <array>

using IPAddress = std::array<uint8_t, 4>;
enum { WIFI_OFF = 0, WIFI_STA = 1, WIFI_AP = 2, WL_CONNECTED = 3, WL_DISCONNECTED = 4 };

inline struct FakeWiFi {
    int modeValue = WIFI_OFF;
    bool connected = false;
    bool persistentSetting = true;
    unsigned beginCalls = 0;
    unsigned modeCalls = 0;
    unsigned disconnectCalls = 0;
    unsigned persistentFalseCalls = 0;
    unsigned forceSleepWakeCalls = 0;
    unsigned softApCalls = 0;
    String lastSsid;
    String lastPassword;

    void forceSleepWake() { ++forceSleepWakeCalls; }
    void persistent(bool value) {
        persistentSetting = value;
        if (!value) ++persistentFalseCalls;
    }
    void mode(int value) {
        modeValue = value;
        ++modeCalls;
        if (value == WIFI_OFF || value == WIFI_AP) connected = false;
    }
    int getMode() const { return modeValue; }
    void begin(const char* name, const char* pass) {
        ++beginCalls;
        lastSsid = name ? name : "";
        lastPassword = pass ? pass : "";
    }
    void disconnect(bool) {
        ++disconnectCalls;
        connected = false;
    }
    int status() const { return connected ? WL_CONNECTED : WL_DISCONNECTED; }
    IPAddress localIP() const { return {192, 168, 1, 42}; }
    IPAddress softAPIP() const { return {192, 168, 4, 1}; }
} WiFi;
