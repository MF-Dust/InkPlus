#pragma once

#include <cassert>

constexpr unsigned SNTP_MAX_SERVERS = 3;
enum { ESP_SNTP_OPMODE_POLL, SNTP_SYNC_STATUS_RESET, SNTP_SYNC_STATUS_COMPLETED };
inline const char* servers[SNTP_MAX_SERVERS] = {nullptr, "previous.invalid", "other.invalid"};
inline bool syncing = false;
inline int syncStatus = SNTP_SYNC_STATUS_COMPLETED;

inline bool esp_sntp_enabled() { return syncing; }
inline void esp_sntp_stop() { assert(syncing); syncing = false; }
inline void esp_sntp_setoperatingmode(int mode) { assert(!syncing && mode == ESP_SNTP_OPMODE_POLL); }
inline void esp_sntp_setservername(unsigned i, const char* name) {
    assert(!syncing && i < SNTP_MAX_SERVERS);
    servers[i] = name;
}
inline void esp_sntp_init() {
    assert(!syncing && servers[0] && !servers[1] && !servers[2]);
    syncing = true;
}
inline void esp_sntp_set_sync_status(int status) { syncStatus = status; }
inline int esp_sntp_get_sync_status() { assert(syncing); return syncStatus; }
