#pragma once

#include <cstdint>
#include <cstring>
#include "config_generated.h"
#include "mount_table.h"

namespace services {

struct WifiSavedNetwork {
    char ssid[33];
    char pass[65];

    void apply(Config& cfg) const {
        std::strcpy(cfg.wifiSsid, ssid);
        std::strcpy(cfg.wifiPassword, pass);
    }
};

// One RecordStore page retains the original wifi.bin layout (ADR-0039).
// Active selection is determined by Config, including on older devices.
struct WifiPage {
    static constexpr uint8_t kSlots = 4;
    uint32_t magic;
    uint16_t version;
    uint8_t count;
    uint8_t legacyActive;
    WifiSavedNetwork entries[kSlots];
    uint32_t checksum;

    int find(const char* ssid) const;
    bool valid() const;
};
static_assert(sizeof(WifiPage) == 404);

class WifiHistory {
public:
    WifiPage page{};
    uint32_t number = 0;
    bool more = false;

    bool load(vfs::MountTable& fs, uint32_t pageNumber);
    // On success the cursor holds the matching page or the first available slot.
    bool locate(vfs::MountTable& fs, const char* ssid);
    // A missing password preserves an existing network or creates an open one.
    bool remember(vfs::MountTable& fs, const char* ssid, const char* pass,
                  WifiPage* beforeWrite = nullptr);
    bool save(vfs::MountTable& fs);
    bool erase(vfs::MountTable& fs, uint8_t slot);

    static bool validSsid(const char* ssid) {
        if (!ssid) return false;
        const size_t len = std::strlen(ssid);
        if (len == 0u || len >= sizeof(WifiSavedNetwork::ssid)) return false;
        for (size_t i = 0; i < len; ++i) {
            const unsigned char c = static_cast<unsigned char>(ssid[i]);
            if (c < 0x20u || c == 0x7Fu) return false;
        }
        return true;
    }

    static bool validPass(const char* pass) {
        if (!pass) return true;
        const size_t len = std::strlen(pass);
        if (len >= sizeof(WifiSavedNetwork::pass)) return false;
        for (size_t i = 0; i < len; ++i) {
            const unsigned char c = static_cast<unsigned char>(pass[i]);
            if (c < 0x20u || c == 0x7Fu) return false;
        }
        return true;
    }
};

inline bool shouldStartWifiSta(bool autoConnect, const char* ssid) {
    return autoConnect && ssid && ssid[0] != '\0';
}

}  // namespace services
