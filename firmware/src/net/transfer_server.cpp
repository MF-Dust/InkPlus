#include "net/transfer_server_internal.h"
#include "progmem.h"
#include "net/web_ui_html.h"

namespace net {

namespace {
static const char kHeaderCacheControlName[] INKSLIP_PROGMEM = "Cache-Control";
static const char kContentTypeHtmlUtf8[] INKSLIP_PROGMEM = "text/html; charset=utf-8";

uint32_t randomForAuth(void*) { return platform::randomU32(); }

// Surfaces a failed start / SoftAP fallback: toast and leave TransferMode via the command queue.
void reportFailure(runtime::AppRuntime& rt, uint32_t nowMs) {
    using namespace services::i18n;
    rt.compositor().showToast(tr(langFromConfig(rt.config().locale), StrId::kTransferStartFailed),
                              nowMs, 3000u);
    rt.commands().push(core::Command::simple(core::CommandType::kExitTransfer));
}
}  // namespace

bool TransferServer::begin(uint32_t nowMs) {
    auth_.begin(randomForAuth, nullptr, nowMs);

    const services::Config& cfg = rt_.config();
    if (cfg.wifiSsid[0]) history_.remember(*rt_.vfs(), cfg.wifiSsid, cfg.wifiPassword);
    const bool trySta = services::shouldStartWifiSta(cfg.wifiAutoConnectEnabled, cfg.wifiSsid);
    wifi_.start(trySta ? cfg.wifiSsid : "", trySta ? cfg.wifiPassword : "", nowMs);
    if (wifi_.mode() == WifiManager::Mode::kOff) return false;

    const char* keys[] = {api::kHeaderCsrf, api::kHeaderAuthToken};
    server_.collectHeaders(keys, 2u);
    // Use one std::function target type for all ordinary HTTP callbacks.
    auto route = [this](const char* path, HTTPMethod method, void (*handler)()) {
        server_.on(path, method, handler);
    };
    route(PGM_C(api::kPathAuth), HTTP_POST, []() { self().handleAuth(); });
    route(PGM_C(api::kPathSystemInfo), HTTP_GET, []() { self().handleSystemInfo(); });
    route(PGM_C(api::kPathSystemTime), HTTP_POST, []() { self().handleSystemTime(); });
    route(PGM_C(api::kPathSystemScreen), HTTP_GET, []() { self().handleSystemScreen(); });
    route(PGM_C(api::kPathConfigGet), HTTP_GET, []() { self().handleConfigGet(); });
    route(PGM_C(api::kPathConfigPatch), HTTP_PATCH, []() { self().handleConfigPatch(); });
    route(PGM_C(api::kPathConfigReset), HTTP_POST, []() { self().handleConfigReset(); });
    route(PGM_C(api::kPathFsList), HTTP_GET, []() { self().handleFsList(); });
    route(PGM_C(api::kPathFsDownload), HTTP_GET, []() { self().handleFsDownload(); });
    server_.on(PGM_C(api::kPathFsUpload), HTTP_POST, +[]() { self().handleFsUploadRequest(); },
               +[]() { self().handleFsUploadChunk(); });
    route(PGM_C(api::kPathFsMkdir), HTTP_POST, []() { self().handleFsMkdir(); });
    route(PGM_C(api::kPathFsMove), HTTP_POST, []() { self().handleFsMove(); });
    route(PGM_C(api::kPathFsDelete), HTTP_DELETE, []() { self().handleFsDelete(); });
    route(PGM_C(api::kPathBookStateGet), HTTP_GET, []() { self().handleBookStateGet(); });
    route(PGM_C(api::kPathBookStateDelete), HTTP_DELETE, []() { self().handleBookStateDelete(); });
    route(PGM_C(api::kPathFontsList), HTTP_GET, []() { self().handleFontsList(); });
    route(PGM_C(api::kPathFontsSetActive), HTTP_PUT, []() { self().handleFontsSetActive(); });
    route(PGM_C(api::kPathFontsInstallSystem), HTTP_POST, []() { self().handleFontsInstallSystem(); });
    server_.on(PGM_C(api::kPathWallpaperPut), HTTP_PUT, +[]() { self().handleWallpaperRequest(); },
               +[]() { self().handleWallpaperChunk(); });
    route(PGM_C(api::kPathWallpaperDelete), HTTP_DELETE, []() { self().handleWallpaperDelete(); });
    route(PGM_C(api::kPathWifiScan), HTTP_GET, []() { self().handleWifiScan(); });
    route(PGM_C(api::kPathWifiNetworks), HTTP_GET, []() { self().handleWifiNetworks(); });
    route(PGM_C(api::kPathWifiNetworks), HTTP_DELETE, []() { self().handleWifiForget(); });
    route(PGM_C(api::kPathWifiSetActive), HTTP_PUT, []() { self().handleWifiSetActive(); });
    server_.on(PGM_C(api::kPathOtaUpload), HTTP_POST, +[]() { self().handleOtaRequest(); },
               +[]() { self().handleOtaChunk(); });
    route(PGM_C(api::kPathWeatherGet), HTTP_ANY, []() {
        if (self().server_.method() == HTTP_GET) self().handleWeatherGet();
        else if (self().server_.method() == HTTP_PUT) self().handleWeatherPut();
        else self().sendError(api::kErrMethodNotAllowed, api::kErrMethodNotAllowedStatus);
    });
    route(PGM_C(api::kPathWeatherSync), HTTP_POST, []() { self().handleWeatherSync(); });
    route(PGM_C(api::kPathWeatherCities), HTTP_GET, []() { self().handleWeatherCities(); });
    route(PGM_C(api::kPathRssGet), HTTP_GET, []() { self().handleRss(false); });
    route(PGM_C(api::kPathRssPut), HTTP_PUT, []() { self().handleRss(true); });
    route(PGM_C(api::kPathMemoGet), HTTP_GET, []() { self().handleMemoGet(); });
    route(PGM_C(api::kPathMemoPut), HTTP_PUT, []() { self().handleMemoPut(); });
    route(PGM_C(api::kPathSystemCacheClear), HTTP_POST, []() { self().handleCacheClear(); });
    route(PGM_C(api::kPathSystemAction), HTTP_POST, []() { self().handleSystemAction(); });
    route("/", HTTP_GET, []() { self().handleRoot(); });
    server_.onNotFound(+[]() { self().handleNotFound(); });
    server_.begin();
    publishPending_ = true;
    return true;
}

void TransferServer::tick(uint32_t nowMs) {
    const bool modeChanged = wifi_.tick(nowMs);
    if (modeChanged) publishPending_ = true;
    if (wifi_.mode() == WifiManager::Mode::kOff) {
        // SoftAP fallback failed after a STA timeout: nothing left to serve.
        stopCaptiveDns();
        if (!failureReported_) {
            failureReported_ = true;
            reportFailure(rt_, nowMs);
        }
        return;
    }
#if !defined(INKSLIP_A7_SIM)
    tickCaptiveDns();
#endif
    publishWorkspace();
    server_.handleClient();
    pollTimeSync(nowMs);
}

void TransferServer::shutdown() {
    timeSync_.stop();
    stopCaptiveDns();
    server_.stop();
    wifi_.stop();
    auth_.end();
    if (uploadWriter_) {
        uploadWriter_->abort();
        uploadWriter_ = nullptr;
    }
    uploadSeen_ = false;
    uploadAuthorized_ = false;
    uploadFailed_ = false;
    uploadErrStatus_ = 0u;
    uploadErrCode_[0] = '\0';
    if (wallpaperWriter_) {
        wallpaperWriter_->abort();
        wallpaperWriter_ = nullptr;
    }
    wallpaperBytes_ = 0u;
    wallpaperFailed_ = false;
    otaAuthorized_ = false;
    otaFailed_ = false;
    otaFinished_ = false;
    otaBytes_ = 0u;
    platform::otaAbort();
    if (runtime::TransferWorkspace* ws = rt_.arena().transfer()) {
        ws->active = false;
        std::memset(ws->pairingPin, 0, sizeof(ws->pairingPin));
        std::memset(ws->apPass, 0, sizeof(ws->apPass));
    }
}

void TransferServer::publishWorkspace() {
    runtime::TransferWorkspace* ws = rt_.arena().transfer();
    if (!ws) {
        publishPending_ = true;
        return;
    }
    if (!publishPending_ && std::strcmp(ws->pairingPin, auth_.pin()) == 0) return;

    const bool ap = wifi_.mode() == WifiManager::Mode::kAp;
    const bool connecting = wifi_.mode() == WifiManager::Mode::kStaConnecting;
    INKSLIP_SNPRINTF_P(ws->pairingPin, sizeof(ws->pairingPin), INKSLIP_PSTR("%s"), auth_.pin());
    INKSLIP_SNPRINTF_P(ws->apSsid, sizeof(ws->apSsid), INKSLIP_PSTR("%s"), wifi_.apSsid());
    INKSLIP_SNPRINTF_P(ws->apPass, sizeof(ws->apPass), INKSLIP_PSTR("%s"), wifi_.apPass());
    INKSLIP_SNPRINTF_P(ws->staSsid, sizeof(ws->staSsid), INKSLIP_PSTR("%s"), wifi_.staSsid());
    INKSLIP_SNPRINTF_P(ws->staIp, sizeof(ws->staIp), INKSLIP_PSTR("%s"), ap ? "" : wifi_.ip());
    if (connecting || wifi_.ip()[0] == '\0') {
        ws->url[0] = '\0';
    } else {
#if defined(INKSLIP_A7_SIM)
        snprintf_P(ws->url, sizeof(ws->url), PSTR("http://%s:8080"), wifi_.ip());
#else
        snprintf_P(ws->url, sizeof(ws->url), PSTR("http://%s"), wifi_.ip());
#endif
    }
    ws->isApMode = ap;
    ws->staConnecting = connecting;
    ws->active = true;
    publishPending_ = false;
    rt_.compositor().invalidate(rt_.compositor().contentRect());
}

void TransferServer::beginJson(uint16_t status, JsonWriter& w) {
    server_.sendHeader(String(FPSTR(kHeaderCacheControlName)), api::kHeaderCacheControl);
    server_.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server_.send(status, String(F("application/json")), String());
    w.begin(sink, &server_);
}

bool TransferServer::sink(void* ctx, const char* data, size_t len) {
    if (len > 0u) static_cast<HttpServer*>(ctx)->sendContent(data, len);
    return true;
}

void TransferServer::endJson(JsonWriter& w) {
    w.finish();
    server_.sendContent("");  // terminate chunked body
}

void TransferServer::sendErrorRaw(const char* code, uint16_t status, uint32_t retryAfterMs) {
    JsonWriter w;
    beginJson(status, w);
    w.objectStart();
    w.key(PGM_C(api::kModelErrorBodyError));
    w.str(code);
    if (retryAfterMs > 0u) {
        w.key(PGM_C(api::kModelErrorBodyRetryAfterMs));
        w.u32(retryAfterMs);
    }
    w.objectEnd();
    endJson(w);
}

bool TransferServer::checkAuthNoSend(services::AuthLevel level, bool csrfRequired,
                                     uint16_t& errStatus, char (&errCode)[kErrorCodeBytes]) {
    String csrf = server_.header(api::kHeaderCsrf);
    String token = server_.header(api::kHeaderAuthToken);
    services::RequestView view;
    view.csrfHeader = csrf.length() ? csrf.c_str() : nullptr;
    view.tokenHeader = token.length() ? token.c_str() : nullptr;
    switch (services::checkRequest(view, level, csrfRequired, auth_)) {
        case services::PolicyError::kOk:
            return true;
        case services::PolicyError::kMissingCsrf:
            errStatus = api::kErrMissingCsrfStatus;
            INKSLIP_PGM_STRNCPY(errCode, api::kErrMissingCsrf, sizeof(errCode) - 1u);
            errCode[sizeof(errCode) - 1u] = '\0';
            return false;
        default:
            errStatus = api::kErrUnauthorizedStatus;
            INKSLIP_PGM_STRNCPY(errCode, api::kErrUnauthorized, sizeof(errCode) - 1u);
            errCode[sizeof(errCode) - 1u] = '\0';
            return false;
    }
}

bool TransferServer::authorize(services::AuthLevel level, bool csrfRequired) {
    uint16_t status = 0u;
    char code[kErrorCodeBytes]{};
    if (checkAuthNoSend(level, csrfRequired, status, code)) return true;
    sendErrorRaw(code, status);
    return false;
}

void TransferServer::tickCaptiveDns() {
    if (wifi_.mode() != WifiManager::Mode::kAp) {
        stopCaptiveDns();
        return;
    }
    if (!dnsStarted_) {
        if (dnsAttempted_) return;
        dnsAttempted_ = true;
        IPAddress apIp;
        if (!apIp.fromString(wifi_.ip())) return;
        if (!dns_.start(53u, String(F("*")), apIp)) return;
        dnsStarted_ = true;
    }
    // Bound work per loop iteration; phone probes usually send A and AAAA together.
    for (uint8_t i = 0u; i < 4u; ++i) dns_.processNextRequest();
}

void TransferServer::stopCaptiveDns() {
    if (dnsStarted_) {
        dns_.stop();
        dnsStarted_ = false;
    }
    dnsAttempted_ = false;
}

void TransferServer::sendPortalRedirect() {
    char location[32];
#if defined(INKSLIP_A7_SIM)
    snprintf_P(location, sizeof(location), PSTR("http://%s:8080/"), wifi_.ip());
#else
    INKSLIP_SNPRINTF_P(location, sizeof(location), INKSLIP_PSTR("http://%s/"), wifi_.ip());
#endif
    server_.sendHeader(String(FPSTR(kHeaderCacheControlName)), api::kHeaderCacheControl);
    server_.sendHeader(String(F("Location")), String(location));
    server_.send_P(302, kContentTypeHtmlUtf8,
                   PSTR("<!doctype html><a href=\"/\">InkSlip</a>"));
}

bool TransferServer::redirectPortalHost(const char* path) {
    const String host = server_.hostHeader();
    if (!services::shouldRedirectPortalRequest(isApMode(), true, path, host.c_str(),
                                               wifi_.ip())) {
        return false;
    }
    sendPortalRedirect();
    return true;
}

void TransferServer::handleRoot() {
    if (redirectPortalHost("/")) return;
    server_.sendHeader(String(FPSTR(kHeaderCacheControlName)), api::kHeaderCacheControl);
    server_.sendHeader(String(F("Content-Encoding")), String(F("gzip")));
    server_.send_P(200, kContentTypeHtmlUtf8,
                   reinterpret_cast<const char*>(kWebUiHtmlGzip), kWebUiHtmlGzipLen);
}

void TransferServer::handleNotFound() {
    const String path = server_.uri();
    const bool getOrHead = server_.method() == HTTP_GET || server_.method() == HTTP_HEAD;
    if (services::shouldRedirectMissingPortalPath(isApMode(), getOrHead, path.c_str())) {
        sendPortalRedirect();
        return;
    }
    sendError(api::kErrNotFound, api::kErrNotFoundStatus);
}

void TransferServer::handleAuth() {
    if (!authorize(services::AuthLevel::kNone, true)) return;
    const uint32_t now = platform::millisNow();
    if (auth_.isLocked(now)) {
        sendError(api::kErrRateLimited, api::kErrRateLimitedStatus, auth_.retryAfterMs(now));
        return;
    }
    String body = server_.arg(String(F("plain")));
    char pin[8];
    if (body.length() == 0u || body.length() > kMaxAuthBodyBytes ||
        !services::jsonFindString(body.c_str(), PGM_C(api::kModelAuthRequestPin), pin, sizeof(pin))) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    char token[services::AuthService::kTokenBufBytes];
    switch (auth_.authenticate(pin, now, token)) {
        case services::AuthService::Result::kOk: {
            JsonWriter w;
            beginJson(200, w);
            w.objectStart();
            w.key(PGM_C(api::kModelAuthResponseToken));
            w.str(token);
            w.objectEnd();
            endJson(w);
            std::memset(token, 0, sizeof(token));
            break;
        }
        case services::AuthService::Result::kBadPin:
            sendError(api::kErrUnauthorized, api::kErrUnauthorizedStatus, auth_.retryAfterMs(now));
            break;
        case services::AuthService::Result::kLockedOut:
            sendError(api::kErrRateLimited, api::kErrRateLimitedStatus, auth_.retryAfterMs(now));
            break;
        default:
            sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
            break;
    }
}

bool TransferServer::selectedSta() const {
    return wifi_.mode() == WifiManager::Mode::kSta &&
           std::strcmp(wifi_.staSsid(), rt_.config().wifiSsid) == 0;
}

bool transferOnSelectedWifi() {
    auto* server = TransferServer::instance();
    return server && server->selectedSta();
}

void TransferServer::pollTimeSync(uint32_t nowMs) {
    if (!rt_.config().autoTimeSyncEnabled || !selectedSta()) {
        timeSync_.stop();
    } else if (!syncAttempted_) {
        syncAttempted_ = true;
        timeSync_.start(rt_.config().ntpServer, nowMs);
    } else {
        timeSync_.tick(rt_, nowMs, true);
    }
}

void TransferServer::sendOk() {
    JsonWriter w;
    beginJson(200, w);
    w.objectStart();
    w.key(PGM_C(api::kModelOkResponseOk));
    w.boolean(true);
    w.objectEnd();
    endJson(w);
}

bool startTransfer(runtime::AppRuntime& rt, uint32_t nowMs) {
    stopTransfer();
    if ((rt.state().boardCaps & core::kCapWifi) == 0u) {
        reportFailure(rt, nowMs);
        return false;
    }
    auto* srv = new (std::nothrow) TransferServer(rt);
    if (!srv) {
        reportFailure(rt, nowMs);
        return false;
    }
    TransferServer::instance() = srv;
    if (!srv->begin(nowMs)) {
        stopTransfer();
        reportFailure(rt, nowMs);
        return false;
    }
    return true;
}

void tickTransfer(uint32_t nowMs) {
    TransferServer* srv = TransferServer::instance();
    if (srv) srv->tick(nowMs);
}

void stopTransfer() {
    TransferServer*& p = TransferServer::instance();
    if (p) {
        p->shutdown();
        delete p;
        p = nullptr;
    } else {
        platform::stopNetwork();
    }
}

bool transferActive() { return TransferServer::instance() != nullptr; }

}  // namespace net
