#include "net/time_sync.h"
#include "api_codecs.h"
#include "app_runtime.h"
#include "i18n_generated.h"
#include <Arduino.h>
#include <time.h>

#if defined(INKSLIP_A7_SIM)
#include "net/a7_network.h"
#elif defined(FIRMWARE_TARGET_ESP8266)
#include <coredecls.h>
#include <lwip/apps/sntp.h>
#else
#include <esp_sntp.h>
#endif

namespace net {
#if defined(FIRMWARE_TARGET_ESP8266) && !defined(INKSLIP_A7_SIM)
// Dispatched on the SDK loop. No callback borrows a screen or network session.
static bool received;
#endif

void TimeSync::start(const char* server, uint32_t nowMs) {
    started_ = nowMs;
    pending_ = true;
#if !defined(INKSLIP_A7_SIM)
#if defined(FIRMWARE_TARGET_ESP8266)
    received = false;
    settimeofday_cb([](bool fromSntp) { if (fromSntp) received = true; });
    configTime(0, 0, server[0] ? server : "pool.ntp.org");
#else
    // STA is already connected. Keep system time in UTC and leave TZ to the display layer.
    if (esp_sntp_enabled()) esp_sntp_stop();
    esp_sntp_set_sync_status(SNTP_SYNC_STATUS_RESET);
    esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, server[0] ? server : "pool.ntp.org");
    for (unsigned i = 1; i < SNTP_MAX_SERVERS; ++i) esp_sntp_setservername(i, nullptr);
    esp_sntp_init();
#endif
#endif
}

void TimeSync::stop() {
    if (!pending_) return;
#if !defined(INKSLIP_A7_SIM)
#if defined(FIRMWARE_TARGET_ESP8266)
    sntp_stop();
#else
    esp_sntp_stop();
#endif
#endif
    pending_ = false;
}

void TimeSync::tick(runtime::AppRuntime& rt, uint32_t nowMs, bool notify) {
    if (!pending_) return;
#if defined(INKSLIP_A7_SIM)
    const auto epoch = a7::network().unixTime;
    const bool ready = epoch != 0;
#elif defined(FIRMWARE_TARGET_ESP8266)
    const bool ready = received;
#else
    const bool ready = esp_sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED;
#endif
    if (!ready && nowMs - started_ < 20000u) return;
    stop();
#if !defined(INKSLIP_A7_SIM)
    const auto epoch = time(nullptr);
#endif
    uint64_t utc = 0u;
    const bool ok = ready && services::runtimeUtcSeconds(static_cast<int64_t>(epoch), utc) && rt.syncUtcSeconds(utc);
    if (ok) {
        rt.mutableState().timeValid = true;
        rt.mutableState().utcSeconds = utc;
    }
    if (notify) {
        using namespace services::i18n;
        rt.compositor().showToast(tr(langFromConfig(rt.config().locale),
                                     ok ? StrId::kSettingsSynced : StrId::kSettingsSyncFailed), nowMs, 2200u);
    }
}

}  // namespace net
