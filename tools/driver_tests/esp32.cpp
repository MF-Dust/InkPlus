#include <cassert>
#include <cstdio>
#include <cstring>
#include "esp_ota_ops.h"
#include "esp_sntp.h"
#include "app_runtime.h"
#include "net/time_sync.h"
#include "platform/platform_hal.h"

static void testUpdate() {
    using namespace platform;
    const uint8_t data[8]{};
    assert(otaSupported() && !otaEnd() && otaWrite(data, 1) == 0);
    ota.present = false;
    assert(!otaBegin(0));
    ota.present = true;
    assert(!otaBegin(9) && !ota.handle);
    ota.failBegin = true;
    assert(!otaBegin(8));
    ota.failBegin = false;
    assert(otaBegin(8) && !otaBegin(0));
    assert(otaWrite(data, 4) == 4);
    otaAbort();
    otaAbort();
    assert(ota.aborted == 1 && !otaEnd());
    assert(otaBegin(0) && !otaEnd());  // Empty upload
    assert(otaBegin(4) && otaWrite(data, 3) == 3 && !otaEnd());
    assert(otaBegin(4) && !otaWrite(data, 5));
    assert(otaBegin(0) && otaWrite(data, 7) == 7 && !otaWrite(data, 2));
    ota.failWrite = true;
    assert(otaBegin(0) && !otaWrite(data, 1) && !otaEnd());
    ota.failWrite = false;
    assert(!ota.active && ota.aborted == 6 && !ota.ended);
    ota.failVerify = true;
    assert(otaBegin(0) && otaWrite(data, 8) == 8 && !otaEnd());
    otaAbort();  // The SDK already consumed the handle.
    ota.failVerify = false;
    ota.failBoot = true;
    assert(otaBegin(8) && otaWrite(data, 8) == 8 && !otaEnd());
    assert(!ota.active && ota.ended == 2 && !ota.selected && ota.aborted == 6);
    ota.failBoot = false;
    assert(otaBegin(0) && otaWrite(data, 2) == 2 && otaWrite(data, 6) == 6 && otaEnd());
    assert(otaBegin(4) && otaWrite(data, 4) == 4 && otaEnd());
    assert(!ota.active && ota.selected == 2 && !otaEnd());
}

static void testSync() {
    vfs::MountTable fs;
    runtime::AppRuntime rt;
    runtime::RuntimeHooks hooks{};
    static uint64_t saved;
    hooks.onSyncUtcSeconds = [](void*, uint64_t utc) { saved = utc; return true; };
    rt.init(&fs, core::kCapWifi, hooks);
    net::TimeSync sync;
    syncing = true;  // A previous service instance left a completed status.
    constexpr uint32_t start = UINT32_MAX - 500u;
    sync.start("time.invalid", start);
    assert(std::strcmp(servers[0], "time.invalid") == 0);
    sync.tick(rt, start + 19999u, false);
    assert(!saved && syncing && sync.pending());
    sync.tick(rt, start + 20000u, false);
    assert(!saved && !syncing && !sync.pending());
    sync.start("", 21000u);
    assert(std::strcmp(servers[0], "pool.ntp.org") == 0);
    syncStatus = SNTP_SYNC_STATUS_COMPLETED;
    sync.tick(rt, 21001u, false);
    assert(saved && rt.state().timeValid && rt.state().utcSeconds == saved && !syncing);
    sync.start("cancel.invalid", 22000u);
    sync.stop();
    sync.stop();
    sync.tick(rt, 22001u, false);
    assert(!syncing && !sync.pending() && rt.state().utcSeconds == saved);
}

int main() {
    testUpdate();
    testSync();
    std::puts("PASS ESP32 OTA abort, verification, retry and SNTP timeout, retry and cancellation");
}
