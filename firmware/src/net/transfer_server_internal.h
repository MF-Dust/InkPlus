#pragma once

#include "net/transfer_server.h"

#include <Arduino.h>
#include <DNSServer.h>

#include <cstdio>
#include <cstring>
#include <new>

#if defined(FIRMWARE_TARGET_ESP8266)
#include <ESP8266WebServer.h>
#if defined(INKSLIP_A7_SIM)
#include "net/a7_network.h"
using HttpServer = esp8266webserver::ESP8266WebServerTemplate<net::a7::Server>;
#else
using HttpServer = ESP8266WebServer;
#endif
#else
#include <WebServer.h>
using HttpServer = WebServer;
#endif

#include "api_codecs.h"
#include "api_contract_generated.h"
#include "app_runtime.h"
#include "auth_service.h"
#include "boards/board_select.h"
#include "book_repository.h"
#include "captive_portal_policy.h"
#include "chunked_json_writer.h"
#include "config_store.h"
#include "fhs_paths.h"
#include "file_browser.h"
#include "i18n_generated.h"
#include "json_extract.h"
#include "net/wifi_manager.h"
#include "net/time_sync.h"
#include "platform/platform_hal.h"
#include "request_policy.h"
#include "resource_package.h"
#include "wifi_history.h"

namespace net {

constexpr size_t kMaxAuthBodyBytes = 64u;
constexpr size_t kErrorCodeBytes = 32u;
static_assert(vfs::MountTable::kMaxPathLen == api::kVfsPathCapacity);
using JsonWriter = services::ChunkedJsonWriter<128>;

#if INKSLIP_USE_PROGMEM
// ESP8266 requires a RAM copy for ordinary C string consumers.
class Pgm {
public:
    static constexpr size_t kCap = 32u;
    template <size_t N>
    explicit Pgm(const char (&p)[N]) {
        static_assert(N <= kCap, "PROGMEM string too long for Pgm buffer");
        INKSLIP_PGM_STRNCPY(buf_, p, N);
        buf_[N - 1u] = '\0';
    }
    const char* c_str() const { return buf_; }

private:
    char buf_[kCap];
};

#define PGM_C(x) (::net::Pgm(x).c_str())
#else
// ESP32 can pass the generated read-only strings directly to HTTP and JSON.
#define PGM_C(x) (x)
#endif

class TransferServer {
public:
    static constexpr uint32_t kMaxWallpaperBytes = 32768u;

    explicit TransferServer(runtime::AppRuntime& rt) : rt_(rt), server_(80) {}

    bool begin(uint32_t nowMs);
    void tick(uint32_t nowMs);
    void shutdown();

    bool selectedSta() const;
    WifiManager::Mode wifiMode() const { return wifi_.mode(); }

    static TransferServer*& instance() {
        static TransferServer* p = nullptr;  // zero-initialized: .bss, 4 B
        return p;
    }

private:
    static TransferServer& self() { return *instance(); }

    void publishWorkspace();

    void beginJson(uint16_t status, JsonWriter& w);
    static bool sink(void* ctx, const char* data, size_t len);
    void endJson(JsonWriter& w);
    void sendErrorRaw(const char* code, uint16_t status, uint32_t retryAfterMs = 0u);

    template <size_t N>
    void sendError(const char (&code)[N], uint16_t status, uint32_t retryAfterMs = 0u) {
        sendErrorRaw(PGM_C(code), status, retryAfterMs);
    }

    void sendOk();
    bool authorize(services::AuthLevel level, bool csrfRequired);
    bool checkAuthNoSend(services::AuthLevel level, bool csrfRequired,
                         uint16_t& errStatus, char (&errCode)[kErrorCodeBytes]);
    void finishFileMutation(const char* from, const char* to);
    bool isApMode() const { return wifi_.mode() == WifiManager::Mode::kAp; }
    void tickCaptiveDns();
    void stopCaptiveDns();
    void sendPortalRedirect();
    bool redirectPortalHost(const char* path);
    void pollTimeSync(uint32_t nowMs);

    // Core & auth routes
    void handleRoot();
    void handleNotFound();
    void handleAuth();
    void handleRss(bool write);

    // FS & book state routes (transfer_routes_fs.cpp)
    bool normalizeUserPathArg(const char* name, char* out, size_t cap, bool allowRoot);
    void handleFsList();
    void handleFsDownload();
    void handleFsUploadChunk();
    void handleFsUploadRequest();
    void handleFsMkdir();
    void handleFsMove();
    void handleFsDelete();
    bool loadBookState(const char* path, runtime::TransferWorkspace& ws);
    void handleBookStateGet();
    void handleBookStateDelete();

    // Fonts, standby media & OTA routes (transfer_routes_media.cpp)
    void appendFonts(const char* dir, runtime::TransferWorkspace::Directory& entries);
    void handleFontsList();
    void handleFontsSetActive();
    void handleFontsInstallSystem();
    void handleWallpaperChunk();
    void handleWallpaperRequest();
    void handleWallpaperDelete();
    void handleWeatherGet();
    void handleWeatherPut();
    void handleWeatherSync();
    void handleWeatherCities();
    void handleMemoGet();
    void handleMemoPut();
    void handleOtaChunk();
    void handleOtaRequest();

    // System, config & Wi-Fi routes (transfer_routes_config.cpp)
    void handleSystemInfo();
    void handleSystemTime();
    void handleSystemScreen();
    void handleSystemAction();
    void handleCacheClear();
    void handleConfigGet();
    void handleConfigPatch();
    void handleConfigReset();
    void commitWifiConfig(runtime::TransferWorkspace::ConfigEdit& edit);
    void changeSavedWifi(const char* ssid, bool forget);
    void handleWifiScan();
    void handleWifiNetworks();
    void handleWifiSetActive();
    void handleWifiForget();

    runtime::AppRuntime& rt_;
    HttpServer server_;
    WifiManager wifi_;
    services::WifiHistory history_{};
    DNSServer dns_;
    bool dnsStarted_ = false;
    bool dnsAttempted_ = false;
    services::AuthService auth_;
    core::IStreamWriter* uploadWriter_ = nullptr;
    bool uploadSeen_ = false;
    bool uploadAuthorized_ = false;
    bool uploadFailed_ = false;
    uint16_t uploadErrStatus_ = 0u;
    char uploadErrCode_[kErrorCodeBytes]{};
    core::IStreamWriter* wallpaperWriter_ = nullptr;
    uint32_t wallpaperBytes_ = 0u;
    bool wallpaperAuthorized_ = false;
    bool wallpaperFailed_ = false;
    bool otaAuthorized_ = false;
    bool otaFailed_ = false;
    bool otaFinished_ = false;
    uint32_t otaBytes_ = 0u;
    bool syncAttempted_ = false;
    TimeSync timeSync_{};
    bool publishPending_ = false;
    bool failureReported_ = false;
};

}  // namespace net
