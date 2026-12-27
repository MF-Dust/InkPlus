#pragma once

#include <algorithm>
#include <cstring>
#include <string>

// Scripted input in small fragments. No device request or credential is logged.
struct WiFiClient {
    static inline std::string response, request;
    static inline bool holdOpen = false;
    void setTimeout(unsigned) {}
    void print(const char* value) { request += value; }
    bool connect(const char*, unsigned) { return true; }
    size_t write(const uint8_t* p, size_t n) {
        request.assign(reinterpret_cast<const char*>(p), n);
        return n;
    }
    int available() const { return std::min<size_t>(response.size(), 131); }
    bool connected() const { return holdOpen || available(); }
    int read() {
        if (response.empty()) return -1;
        const auto c = static_cast<unsigned char>(response.front());
        response.erase(0, 1);
        return c;
    }
    int read(uint8_t* dst, size_t n) {
        n = std::min(n, response.size());
        std::memcpy(dst, response.data(), n);
        response.erase(0, n);
        return n;
    }
    void stop() {}
};
