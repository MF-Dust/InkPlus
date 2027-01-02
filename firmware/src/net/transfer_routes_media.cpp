#include <new>
#include "progmem.h"
#include "net/network_transport.h"
#include "net/transfer_server_internal.h"
#include "net/weather_sync.h"
#include "weather_provider.h"

namespace net {

namespace {
static const char kArgPlain[] INKSLIP_PROGMEM = "plain";
}  // namespace

void TransferServer::appendFonts(const char* dir, runtime::TransferWorkspace::Directory& entries) {
    if (entries.count >= entries.kMaxItems) return;
    struct Collector {
        const char* dir;
        runtime::TransferWorkspace::Directory& entries;
    } collector{dir, entries};
    auto collect = [](void* user, const char* name, uint32_t size, bool isDir, bool) {
        if (isDir || !vfs::hasExtensionIgnoreCase(name, ".rfnt")) return true;
        auto& c = *static_cast<Collector*>(user);
        char path[vfs::MountTable::kMaxPathLen];
        if (!vfs::joinPath(c.dir, name, path, sizeof(path))) return true;
        return c.entries.append(path, size, false, false) && c.entries.count < c.entries.kMaxItems;
    };
    rt_.vfs()->listDirStream(dir, collect, &collector, entries.kMaxItems * 4u);
}

void TransferServer::handleFontsList() {
    if (!authorize(services::AuthLevel::kToken, false)) return;
    runtime::TransferWorkspace* ws = rt_.arena().transfer();
    if (!ws || !rt_.vfs()) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    auto& entries = ws->beginRequest<runtime::TransferWorkspace::Directory>();
    const auto& count = entries.count;
    appendFonts(vfs::kSystemFontsDir, entries);
    appendFonts(vfs::kFontsDir, entries);
    if (auto* sd = rt_.sdStorage(); sd && count < runtime::TransferWorkspace::kMaxFileEntries &&
                                     sd->ensureLoaded()) {
        const uint8_t total = sd->partitionCount();
        for (uint8_t i = 0u; i < total && count < runtime::TransferWorkspace::kMaxFileEntries; ++i) {
            core::PartitionInfo info{};
            if (!sd->partitionAt(i, info) || info.state != core::PartitionState::kMounted) continue;
            char dir[48]{};
            if (INKSLIP_SNPRINTF_P(dir, sizeof(dir), INKSLIP_PSTR("%s/fonts"), info.path) > 0) {
                appendFonts(dir, entries);
            }
        }
    }
    JsonWriter w;
    beginJson(200, w);
    w.objectStart();
    w.key(PGM_C(api::kModelFontsListResponseActivePath));
    w.str(rt_.config().readingFontPath);
    w.key(PGM_C(api::kModelFontsListResponseActiveUiPath));
    w.str(rt_.config().uiFontPath);
    w.key(PGM_C(api::kModelFontsListResponseEntries));
    w.arrayStart();
    for (size_t i = 0; i < count; ++i) {
        const auto& entry = entries.items[i];
        const char* entryPath = entries.nameAt(i);
        w.objectStart();
        w.key(PGM_C(api::kModelFontEntryPath));
        w.str(entryPath);
        w.key(PGM_C(api::kModelFontEntrySize));
        w.u32(entry.size);
        const bool system = vfs::pathHasPrefix(entryPath, vfs::kSystemFontsDir);
        w.key(PGM_C(api::kModelFontEntrySystem));
        w.boolean(system);
        w.key(PGM_C(api::kModelFontEntryValid));
        w.boolean(services::ResourcePackageValidator::validateRfntFile(*rt_.vfs(), entryPath).ok());
        w.objectEnd();
    }
    w.arrayEnd();
    w.objectEnd();
    endJson(w);
}

void TransferServer::handleFontsSetActive() {
    if (!authorize(services::AuthLevel::kToken, true)) return;
    String body = server_.arg(String(FPSTR(kArgPlain)));
    char raw[vfs::MountTable::kMaxPathLen];
    char path[vfs::MountTable::kMaxPathLen];
    char target[12];
    INKSLIP_PGM_STRNCPY(target, INKSLIP_PSTR("reading"), sizeof(target));
    target[sizeof(target) - 1] = '\0';
    if (INKSLIP_PGM_STRSTR(body.c_str(), INKSLIP_PSTR("\"target\"")) != nullptr &&
        !services::jsonFindString(body.c_str(), "target", target, sizeof(target))) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    const bool uiFont = INKSLIP_PGM_STRCMP(target, INKSLIP_PSTR("ui")) == 0;
    if (!uiFont && INKSLIP_PGM_STRCMP(target, INKSLIP_PSTR("reading")) != 0) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    if (body.length() == 0u || body.length() > 220u ||
        !services::jsonFindString(body.c_str(), "path", raw, sizeof(raw)) ||
        !vfs::normalizePath(raw, path, sizeof(path)) ||
        std::strlen(path) >= sizeof(rt_.config().readingFontPath) ||
        (!vfs::isUserVisiblePath(path) && !vfs::pathHasPrefix(path, vfs::kSystemFontsDir)) ||
        services::ResourcePackageValidator::validateRfntFile(*rt_.vfs(), path).ok() == false) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    char* targetPath = uiFont ? rt_.config().uiFontPath : rt_.config().readingFontPath;
    const size_t targetCap =
        uiFont ? sizeof(rt_.config().uiFontPath) : sizeof(rt_.config().readingFontPath);
    const size_t pathLen = std::strlen(path);
    if (pathLen >= targetCap) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    std::memcpy(targetPath, path, pathLen + 1u);
    if (!rt_.commands().push(core::Command::simple(core::CommandType::kSaveConfig))) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    sendOk();
}

void TransferServer::handleFontsInstallSystem() {
    if (!authorize(services::AuthLevel::kToken, true)) return;
    if (!rt_.vfs()) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    char sdFontPath[64]{};
    bool haveSdFont = false;
    if (auto* sd = rt_.sdStorage(); sd && sd->ensureLoaded()) {
        const uint8_t total = sd->partitionCount();
        for (uint8_t i = 0u; i < total; ++i) {
            core::PartitionInfo info{};
            if (!sd->partitionAt(i, info) || info.state != core::PartitionState::kMounted) continue;
            char candidate[64]{};
            if (INKSLIP_SNPRINTF_P(candidate, sizeof(candidate), INKSLIP_PSTR("%s/fonts/fusion12.rfnt"), info.path) > 0 &&
                rt_.vfs()->exists(candidate)) {
                INKSLIP_SNPRINTF_P(sdFontPath, sizeof(sdFontPath), INKSLIP_PSTR("%s"), candidate);
                haveSdFont = true;
                break;
            }
        }
    }
    const char* source = haveSdFont
                             ? sdFontPath
                             : (rt_.vfs()->exists(vfs::kFontsDefaultFont) ? vfs::kFontsDefaultFont
                                                                          : nullptr);
    runtime::TransferWorkspace* ws = rt_.arena().transfer();
    if (!source || !ws || !ws->bookStream.open(*rt_.vfs(), source)) {
        sendError(api::kErrNotFound, api::kErrNotFoundStatus);
        return;
    }
    core::IStreamWriter* writer = rt_.vfs()->openWriteStream(vfs::kSystemDefaultFontTmp);
    if (!writer) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    bool ok = true;
    uint32_t offset = 0u;
    while (offset < ws->bookStream.size()) {
        const size_t want = (ws->bookStream.size() - offset) < sizeof(ws->ioBuf)
                                ? ws->bookStream.size() - offset : sizeof(ws->ioBuf);
        const size_t got = ws->bookStream.readAt(offset, ws->ioBuf, want);
        if (got == 0u || got > want || !writer->write(ws->ioBuf, got)) { ok = false; break; }
        offset += static_cast<uint32_t>(got);
        platform::yieldCpu();
    }
    if (ok) ok = writer->commit(); else writer->abort();
    if (!ok || !services::ResourcePackageValidator::installValidatedFont(
                   *rt_.vfs(), vfs::kSystemDefaultFontTmp, vfs::kSystemDefaultFont).ok()) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    // Empty uiFontPath selects the system default, so a font installation must
    // reopen the permanent UI source to pick up the replaced file and clear stale caches.
    const char* activeUi = rt_.config().uiFontPath;
    if (activeUi[0] == '\0' || std::strcmp(activeUi, vfs::kSystemDefaultFont) == 0) {
        (void)rt_.reloadUiFont(true, true);
    }
    sendOk();
}

void TransferServer::handleWallpaperChunk() {
    HTTPUpload& upload = server_.upload();
    if (upload.status == UPLOAD_FILE_START) {
        if (wallpaperWriter_) wallpaperWriter_->abort();
        wallpaperAuthorized_ = authorize(services::AuthLevel::kToken, true);
        wallpaperFailed_ = !wallpaperAuthorized_;
        wallpaperBytes_ = 0u;
        wallpaperWriter_ = nullptr;
        if (!wallpaperFailed_ && rt_.vfs()) {
            wallpaperWriter_ = rt_.vfs()->openWriteStream(vfs::kWallpaperStatePath);
            if (!wallpaperWriter_) wallpaperFailed_ = true;
        } else {
            wallpaperFailed_ = true;
        }
        return;
    }
    if (!wallpaperAuthorized_ || wallpaperFailed_ || !wallpaperWriter_) return;
    if (upload.status == UPLOAD_FILE_WRITE) {
        if (upload.currentSize > kMaxWallpaperBytes - wallpaperBytes_ ||
            !wallpaperWriter_->write(upload.buf, upload.currentSize)) {
            wallpaperFailed_ = true;
        } else {
            wallpaperBytes_ += static_cast<uint32_t>(upload.currentSize);
        }
    } else if (upload.status == UPLOAD_FILE_END) {
        if (wallpaperBytes_ == 0u || !wallpaperWriter_->commit()) wallpaperFailed_ = true;
        wallpaperWriter_ = nullptr;
    } else if (upload.status == UPLOAD_FILE_ABORTED) {
        wallpaperWriter_->abort();
        wallpaperWriter_ = nullptr;
        wallpaperFailed_ = true;
    }
}

void TransferServer::handleWallpaperRequest() {
    if (!wallpaperAuthorized_) return;
    if (wallpaperWriter_) {
        wallpaperWriter_->abort();
        wallpaperWriter_ = nullptr;
        wallpaperFailed_ = true;
    }
    if (wallpaperFailed_) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    sendOk();
}

void TransferServer::handleWallpaperDelete() {
    if (!authorize(services::AuthLevel::kToken, true)) return;
    if (!rt_.vfs() || !rt_.vfs()->remove(vfs::kWallpaperStatePath)) {
        sendError(api::kErrNotFound, api::kErrNotFoundStatus);
        return;
    }
    sendOk();
}

void TransferServer::handleWeatherGet() {
    if (!authorize(services::AuthLevel::kToken, false)) return;
    const auto& st = rt_.state();
    const bool stale = st.timeValid && st.weather.isStale(st.utcSeconds);
    const bool indoorSupported = (st.boardCaps & core::kCapTempHumi) != 0u;
    const int16_t indoorTempTenths = static_cast<int16_t>(
        st.indoorTempC >= 0.0f ? (st.indoorTempC * 10.0f + 0.5f)
                               : (st.indoorTempC * 10.0f - 0.5f));
    const uint8_t indoorHumiPct = st.indoorHumiPct < 0.0f
                                      ? 0u
                                      : (st.indoorHumiPct > 100.0f
                                             ? 100u
                                             : static_cast<uint8_t>(st.indoorHumiPct + 0.5f));
    JsonWriter w;
    beginJson(200u, w);
    (void)services::writeWeatherStatusJson(st.weather, stale, indoorSupported, st.indoorValid,
                                           indoorTempTenths, indoorHumiPct, st.indoorRange,
                                           st.weatherSync, w);
    endJson(w);
}

void TransferServer::handleWeatherPut() {
    if (!authorize(services::AuthLevel::kToken, true)) return;
    auto* ws = rt_.arena().transfer();
    if (!ws || !rt_.vfs()) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    String body = server_.arg(String(FPSTR(kArgPlain)));
    if (body.length() == 0u || body.length() > 900u) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    auto& snap = ws->beginRequest<services::WeatherSnapshot>();
    if (!services::parseWeatherJson(body.c_str(), rt_.state().utcSeconds, snap)) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    vfs::VfsRecordStore store(*rt_.vfs(), vfs::kWeatherStatePath);
    if (!services::WeatherStore::saveValidated(store, snap)) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    rt_.mutableState().weather = snap;
    rt_.notifyWeatherUpdated();
    sendOk();
}

void TransferServer::handleWeatherSync() {
    if (!authorize(services::AuthLevel::kToken, true)) return;
    requestWeatherSync(true);
    sendOk();
}

void TransferServer::handleWeatherCities() {
    if (!authorize(services::AuthLevel::kToken, false)) return;
    if (!selectedSta()) {
        sendErrorRaw("offline", 409u);
        return;
    }
    String q = server_.arg(String(F("q")));
    q.trim();
    if (q.length() > 48u) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    char path[192]{};
    if (q.length() == 0u) {
        INKSLIP_PGM_STRNCPY(path, INKSLIP_PSTR("/wtr-v3/location/city/hots?locale=zh_cn"), sizeof(path) - 1u);
    } else {
        char encoded[144]{};
        if (!services::urlEncodePercent(q.c_str(), encoded, sizeof(encoded))) {
            sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
            return;
        }
        INKSLIP_SNPRINTF_P(path, sizeof(path),
                           INKSLIP_PSTR("/wtr-v3/location/city/search?name=%s&locale=zh_cn"),
                           encoded);
    }
    auto* filter = new (std::nothrow) services::XiaomiCityFilter();
    if (!filter) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    filter->reset();
    TcpClient client;
    client.setTimeout(3000u);
    char host[32]{};
    INKSLIP_PGM_STRNCPY(host, INKSLIP_PSTR("weatherapi.market.xiaomi.com"), sizeof(host) - 1u);
    bool ok = false;
    if (client.connect(host, 80u)) {
        client.print(F("GET "));
        client.print(path);
        client.print(F(" HTTP/1.0\r\nHost: "));
        client.print(host);
        client.print(F("\r\nUser-Agent: InkSlip/2\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n"));
        const uint32_t deadline = millis() + 6500u;
        bool inBody = false;
        bool statusLineDone = false;
        bool statusOk = false;
        char statusLine[48]{};
        size_t statusLen = 0u;
        char tail[4]{};
        bool streamError = false;
        while (static_cast<int32_t>(millis() - deadline) < 0) {
            if (client.available() <= 0) {
                if (!client.connected()) break;
                delay(2);
                yield();
                continue;
            }
            int budget = 256;
            while (budget-- > 0 && client.available() > 0) {
                const int ch = client.read();
                if (ch < 0) break;
                const char c = static_cast<char>(ch);
                if (!inBody) {
                    if (!statusLineDone) {
                        if (c == '\n') {
                            statusLineDone = true;
                            statusOk = (INKSLIP_PGM_STRSTR(statusLine, INKSLIP_PSTR(" 200")) != nullptr);
                        } else if (c != '\r' && statusLen + 1u < sizeof(statusLine)) {
                            statusLine[statusLen++] = c;
                            statusLine[statusLen] = '\0';
                        }
                    }
                    tail[0] = tail[1]; tail[1] = tail[2]; tail[2] = tail[3]; tail[3] = c;
                    if (tail[0] == '\r' && tail[1] == '\n' && tail[2] == '\r' && tail[3] == '\n') {
                        if (!statusOk) {
                            streamError = true;
                            break;
                        }
                        inBody = true;
                    }
                } else {
                    if (!filter->feed(c)) {
                        streamError = true;
                        break;
                    }
                }
            }
            if (streamError || (inBody && filter->full())) break;
        }
        ok = inBody && !streamError;
        client.stop();
    }
    if (!ok) {
        delete filter;
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    JsonWriter w;
    beginJson(200u, w);
    w.arrayStart();
    for (uint8_t i = 0u; i < filter->count(); ++i) {
        const auto& c = filter->at(i);
        w.objectStart();
        w.key("name");
        w.str(c.name);
        w.key("affiliation");
        w.str(c.affiliation);
        w.key("locationKey");
        w.str(c.locationKey);
        w.objectEnd();
    }
    w.arrayEnd();
    endJson(w);
    delete filter;
}

void TransferServer::handleRss(bool write) {
    if (!authorize(services::AuthLevel::kToken, write)) return;
    auto* ws = rt_.arena().transfer();
    if (!ws || !rt_.vfs()) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    auto& cfg = ws->beginRequest<services::RssConfig>();
    const bool loaded = cfg.load(*rt_.vfs());
    if (!write) {
        JsonWriter w;
        beginJson(200u, w);
        services::writeRssJson(cfg, w);
        endJson(w);
    } else {
        static_assert(sizeof(cfg) <= sizeof(ws->ioBuf));
        if (loaded) std::memcpy(ws->ioBuf, &cfg, sizeof(cfg));
        const String body = server_.arg(String(FPSTR(kArgPlain)));
        if (body.length() > 2304u || std::strlen(body.c_str()) != body.length() ||
            !services::parseRssJson(body.c_str(), cfg)) {
            sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        } else if (loaded && !std::memcmp(ws->ioBuf, &cfg, sizeof(cfg))) {
            sendOk();
        } else if (!cfg.save(*rt_.vfs())) {
            sendError(api::kErrInternal, api::kErrInternalStatus);
        } else sendOk();
        std::memset(ws->ioBuf, 0, sizeof(cfg));
    }
    std::memset(&cfg, 0, sizeof(cfg));
}

void TransferServer::handleMemoGet() {
    if (!authorize(services::AuthLevel::kToken, false)) return;
    auto* ws = rt_.arena().transfer();
    if (!ws || !rt_.vfs()) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    vfs::VfsRecordStore store(*rt_.vfs(), vfs::kMemoSlipStatePath);
    auto& memo = ws->beginRequest<services::MemoSlipStore::Record>();
    if (!services::MemoSlipStore::loadRecord(store, memo)) {
        sendError(api::kErrNotFound, api::kErrNotFoundStatus);
        return;
    }
    JsonWriter w;
    beginJson(200, w);
    (void)services::writeMemoSlipJson(memo.slip, w);
    endJson(w);
}

void TransferServer::handleMemoPut() {
    if (!authorize(services::AuthLevel::kToken, true)) return;
    auto* ws = rt_.arena().transfer();
    if (!ws || !rt_.vfs()) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    String body = server_.arg(String(FPSTR(kArgPlain)));
    if (body.length() == 0u || body.length() > 420u) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    auto& memo = ws->beginRequest<services::MemoSlipStore::Record>();
    if (!services::parseMemoSlipJson(body.c_str(), memo.slip)) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    vfs::VfsRecordStore store(*rt_.vfs(), vfs::kMemoSlipStatePath);
    if (!services::MemoSlipStore::saveRecord(store, memo)) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    sendOk();
}

void TransferServer::handleOtaChunk() {
    HTTPUpload& upload = server_.upload();
    if (upload.status == UPLOAD_FILE_START) {
        otaAuthorized_ = authorize(services::AuthLevel::kToken, true);
        otaFinished_ = false;
        otaFailed_ = !otaAuthorized_ || !platform::otaSupported() ||
                     !platform::otaBegin(upload.totalSize);
        otaBytes_ = 0u;
        if (otaFailed_ && otaAuthorized_ && platform::otaSupported()) platform::otaAbort();
        return;
    }
    if (!otaAuthorized_ || otaFailed_) return;
    if (upload.status == UPLOAD_FILE_WRITE) {
        const size_t written = platform::otaWrite(upload.buf, upload.currentSize);
        otaBytes_ += static_cast<uint32_t>(written);
        if (written != upload.currentSize) otaFailed_ = true;
    } else if (upload.status == UPLOAD_FILE_END) {
        if (otaBytes_ == 0u || !platform::otaEnd()) otaFailed_ = true;
        otaFinished_ = !otaFailed_;
    } else if (upload.status == UPLOAD_FILE_ABORTED) {
        platform::otaAbort();
        otaFailed_ = true;
    }
}

void TransferServer::handleOtaRequest() {
    if (!otaAuthorized_) return;
    if (otaFailed_ || !otaFinished_) {
        platform::otaAbort();
        if (platform::otaSupported()) sendError(api::kErrInternal, api::kErrInternalStatus);
        else sendError(api::kErrUnsupported, api::kErrUnsupportedStatus);
        otaAuthorized_ = false;
        return;
    }
    sendOk();
    otaAuthorized_ = false;
    otaFinished_ = false;
    (void)rt_.commands().push(core::Command::simple(core::CommandType::kReboot));
}

}  // namespace net
