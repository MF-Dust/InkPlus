#pragma once

#include <string>
inline std::string fakeServer;
inline void configTime(int, int, const char* server) { fakeServer = server; }
inline void sntp_stop() { fakeServer.clear(); }
