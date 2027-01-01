#pragma once
#include <cstddef>
#include <cstdint>

struct WiFiClient {
    void setTimeout(unsigned) {}
    bool connect(const char*, unsigned) { return false; }
    void stop() {}
    size_t write(const uint8_t*, size_t n) { return n; }
    int available() const { return 0; }
    int read() { return -1; }
};
