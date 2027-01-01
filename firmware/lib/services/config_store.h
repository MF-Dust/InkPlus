#pragma once

#include "config_generated.h"
#include "mount_table.h"

namespace services {

// Called after a successful FileBrowser mutation. Paths must be normalized.
// A null destination denotes deletion. Returns true when Config needs saving.
bool updateFileReferences(Config& cfg, const char* from, const char* to);

// Streaming line-by-line configuration persistence over /etc/config.cfg (+ .bak fallback).
// Keeps all stack buffers <= 256 B for ESP8266 4 KB stack safety (ADR-0011).
class ConfigStore {
public:
    // Load from primary (/etc/config.cfg) with automatic fallback to /etc/config.cfg.bak.
    // Populates schema defaults first so missing optional keys get deterministic defaults.
    // Returns true if either primary or backup validated (matching version and CRC).
    static bool load(const vfs::MountTable& vfs, Config& out);

    // Stream-write to /etc/config.cfg.tmp, rotate primary -> .bak, and rename .tmp -> primary.
    static bool save(vfs::MountTable& vfs, const Config& cfg);

    static void resetDefaults(Config& cfg, bool preserveUserState = true) {
        configInitDefaults(cfg, preserveUserState);
    }
};

}  // namespace services
