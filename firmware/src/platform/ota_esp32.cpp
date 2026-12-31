#include "platform_hal.h"

#if INKSLIP_TARGET_ESP32_FAMILY
#include <esp_ota_ops.h>

namespace platform {
namespace {
// TransferServer serializes uploads. A non-null partition owns exactly one live handle.
const esp_partition_t* target = nullptr;
esp_ota_handle_t handle{};
size_t expected = 0;
size_t written = 0;
}  // namespace

bool otaSupported() { return true; }

bool otaBegin(size_t imageBytes) {
    if (target) return false;
    const auto* next = esp_ota_get_next_update_partition(nullptr);
    if (!next || imageBytes > next->size) return false;
    if (esp_ota_begin(next, OTA_WITH_SEQUENTIAL_WRITES, &handle) != ESP_OK) return false;
    target = next;
    expected = imageBytes;  // Multipart uploads may start with an unknown length.
    written = 0;
    return true;
}

void otaAbort() {
    if (target) {
        esp_ota_abort(handle);
        target = nullptr;
    }
}

size_t otaWrite(const uint8_t* data, size_t len) {
    if (!target || !len) return 0;
    const size_t limit = expected ? expected : target->size;
    if (!data || len > limit - written || esp_ota_write(handle, data, len) != ESP_OK) {
        otaAbort();
        return 0;
    }
    written += len;
    return len;
}

bool otaEnd() {
    if (!target) return false;
    if (!written || (expected && written != expected)) {
        otaAbort();
        return false;
    }
    // esp_ota_end consumes the handle even when image verification fails.
    const auto* next = target;
    target = nullptr;
    return esp_ota_end(handle) == ESP_OK && esp_ota_set_boot_partition(next) == ESP_OK;
}

}  // namespace platform
#endif
