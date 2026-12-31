#pragma once
#include "Arduino.h"
#include <cassert>
#include <vector>

enum { MSBFIRST, SPI_MODE0 };
struct SPISettings { SPISettings(int, int, int) {} };
inline struct FakeSpi {
    bool present = true;
    uint8_t command = 0;
    uint8_t border = 0;
    uint8_t updateCtrl = 0;
    unsigned bursts = 0;
    unsigned transactions = 0;
    std::vector<uint8_t> data;
    std::vector<uint8_t> ram;
    void beginTransaction(SPISettings) { ++transactions; }
    void endTransaction() {}
    uint8_t transfer(uint8_t b) {
        if (levels[15] == HIGH) return present ? 1 : 0xFF;
        if (levels[0] == LOW) {
            command = b;
            data.clear();
            if (b == 0x24) {
                ram.clear();
                bursts = 0;
            }
        } else if (command == 0x24) {
            ram.push_back(b);
        } else {
            if (command == 0x3C) border = b;
            if (command == 0x22) updateCtrl = b;
            data.push_back(b);
        }
        return 0;
    }
    void writeBytes(const uint8_t* buf, uint32_t len) {
        assert(len && len <= 64 && (reinterpret_cast<uintptr_t>(buf) & 3u) == 0);
        ++bursts;
        for (uint32_t i = 0; i < len; ++i) (void)transfer(buf[i]);
    }
} SPI;
