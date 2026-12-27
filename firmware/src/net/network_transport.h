#pragma once

#if defined(INKSLIP_A7_SIM)
#include "net/a7_network.h"
#elif defined(FIRMWARE_TARGET_ESP8266)
#include <ESP8266WiFi.h>
#include <WiFiClient.h>
#else
#include <WiFi.h>
#include <WiFiClient.h>
#endif

namespace net {

#if defined(INKSLIP_A7_SIM)
inline a7::Radio radio;
using TcpClient = a7::Client;
#else
inline auto& radio = WiFi;
using TcpClient = WiFiClient;
#endif

// The ESP8266 starts with its modem asleep, including after leaving TransferMode.
inline void wakeRadio() {
#if defined(FIRMWARE_TARGET_ESP8266)
    radio.forceSleepWake();
    delay(1);
#endif
    radio.persistent(false);
}

inline void startStation(const char* ssid, const char* password) {
    wakeRadio();
    radio.mode(WIFI_STA);
    radio.begin(ssid, password);
}

}  // namespace net
