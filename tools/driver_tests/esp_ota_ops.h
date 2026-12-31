#pragma once

#include <cassert>
#include <cstddef>
#include <cstdint>

using esp_ota_handle_t = uint32_t;
struct esp_partition_t { size_t size; };
constexpr int ESP_OK = 0;
constexpr size_t OTA_WITH_SEQUENTIAL_WRITES = 0xfffffffeu;

inline struct FakeOta {
    esp_partition_t partition{8};
    bool present = true, active = false;
    bool failBegin = false, failWrite = false, failVerify = false, failBoot = false;
    unsigned aborted = 0, ended = 0, selected = 0;
    esp_ota_handle_t handle = 0;
    size_t bytes = 0;
} ota;

inline const esp_partition_t* esp_ota_get_next_update_partition(const esp_partition_t*) {
    return ota.present ? &ota.partition : nullptr;
}
inline int esp_ota_begin(const esp_partition_t* p, size_t size, esp_ota_handle_t* out) {
    assert(!ota.active && p == &ota.partition && size == OTA_WITH_SEQUENTIAL_WRITES);
    if (ota.failBegin) return -1;
    ota.active = true;
    ota.bytes = 0;
    *out = ++ota.handle;
    return ESP_OK;
}
inline int esp_ota_write(esp_ota_handle_t handle, const void* data, size_t len) {
    assert(ota.active && handle == ota.handle && data && len <= ota.partition.size - ota.bytes);
    if (ota.failWrite) return -1;
    ota.bytes += len;
    return ESP_OK;
}
inline int esp_ota_abort(esp_ota_handle_t handle) {
    assert(ota.active && handle == ota.handle);
    ota.active = false;
    ++ota.aborted;
    return ESP_OK;
}
inline int esp_ota_end(esp_ota_handle_t handle) {
    assert(ota.active && handle == ota.handle && ota.bytes);
    ota.active = false;
    ++ota.ended;
    return ota.failVerify ? -1 : ESP_OK;
}
inline int esp_ota_set_boot_partition(const esp_partition_t* p) {
    assert(!ota.active && p == &ota.partition && !ota.failVerify);
    if (ota.failBoot) return -1;
    ++ota.selected;
    return ESP_OK;
}
