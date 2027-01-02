#include "net/transfer_server_internal.h"
#include "progmem.h"

namespace net {

void TransferServer::handleSystemInfo() {
    if (!authorize(services::AuthLevel::kToken, false)) return;
    auto* sd = rt_.sdStorage();
    if (sd) sd->refreshStorageStats();
    const runtime::AppState& st = rt_.state();
    JsonWriter w;
    beginJson(200, w);
    w.objectStart();
    w.key(PGM_C(api::kModelSystemInfoApiVersion));
    w.u32(api::kApiVersion);
    w.key(PGM_C(api::kModelSystemInfoBoard));
    w.str(board::kBoardName);
    w.key(PGM_C(api::kModelSystemInfoCaps));
    w.u32(st.boardCaps);
    w.key(PGM_C(api::kModelSystemInfoWifiMode));
    PGM_P wifiMode = PSTR("off");
    switch (wifi_.mode()) {
        case WifiManager::Mode::kAp: wifiMode = PSTR("ap"); break;
        case WifiManager::Mode::kStaConnecting: wifiMode = PSTR("sta_connecting"); break;
        case WifiManager::Mode::kSta: wifiMode = PSTR("sta_connected"); break;
        case WifiManager::Mode::kOff: break;
    }
    char modeBuf[16];
    strncpy_P(modeBuf, wifiMode, sizeof(modeBuf) - 1u);
    modeBuf[sizeof(modeBuf) - 1u] = '\0';
    w.str(modeBuf);
    w.key(PGM_C(api::kModelSystemInfoTransferActive));
    w.boolean(st.transferActive);
    w.key(PGM_C(api::kModelSystemInfoSdMounted));
    w.boolean(sd ? sd->anyMounted() : st.sdMounted);
    w.key(PGM_C(api::kModelSystemInfoTimeValid));
    w.boolean(st.timeValid);
    w.key(PGM_C(api::kModelSystemInfoUtcSeconds));
    w.u64(st.timeValid ? st.utcSeconds : 0ULL);
    w.key(PGM_C(api::kModelSystemInfoBatteryValid));
    w.boolean(st.batteryValid);
    w.key(PGM_C(api::kModelSystemInfoBatteryPct));
    w.u32(st.batteryPct);
    w.key(PGM_C(api::kModelSystemInfoFreeHeap));
    w.u32(platform::freeHeapBytes());
    w.key(PGM_C(api::kModelSystemInfoMaxFreeBlock));
    w.u32(platform::maxFreeBlockBytes());
    w.key(PGM_C(api::kModelSystemInfoUptimeMs));
    w.u32(platform::millisNow());
    if (sd) {
        w.key(PGM_C(api::kModelSystemInfoPartitions));
        w.arrayStart();
        const uint8_t total = sd->partitionCount();
        for (uint8_t i = 0u; i < total; ++i) {
            core::PartitionInfo info{};
            if (!sd->partitionAt(i, info)) continue;
            w.objectStart();
            w.key(PGM_C(api::kModelPartitionInfoNumber));
            w.u32(info.number);
            w.key(PGM_C(api::kModelPartitionInfoPath));
            w.str(info.path);
            w.key(PGM_C(api::kModelPartitionInfoLabel));
            w.str(info.label);
            w.key(PGM_C(api::kModelPartitionInfoState));
            PGM_P stateText = PSTR("mount_failed");
            switch (info.state) {
                case core::PartitionState::kMounted: stateText = PSTR("mounted"); break;
                case core::PartitionState::kUnsupportedFs: stateText = PSTR("unsupported_fs"); break;
                case core::PartitionState::kLimitExceeded: stateText = PSTR("limit_exceeded"); break;
                case core::PartitionState::kMountFailed:
                default: break;
            }
            char stateBuf[16];
            strncpy_P(stateBuf, stateText, sizeof(stateBuf) - 1u);
            stateBuf[sizeof(stateBuf) - 1u] = '\0';
            w.str(stateBuf);
            if (info.state == core::PartitionState::kMounted) {
                w.key(PGM_C(api::kModelPartitionInfoTotalBytes));
                w.u64(info.totalBytes);
                w.key(PGM_C(api::kModelPartitionInfoFreeBytes));
                w.u64(info.freeBytes);
            }
            w.objectEnd();
        }
        w.arrayEnd();
    }
    w.objectEnd();
    endJson(w);
}

void TransferServer::handleSystemTime() {
    if (!authorize(services::AuthLevel::kToken, true)) return;
    String body = server_.arg(String(F("plain")));
    uint64_t parsed = 0u;
    if (body.length() > 64u || !services::parseSystemTimeJson(body.c_str(), parsed)) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    syncAttempted_ = true;
    timeSync_.stop();
    if (!rt_.syncUtcSeconds(parsed)) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    rt_.mutableState().timeValid = true;
    rt_.mutableState().utcSeconds = parsed;
#if defined(INKSLIP_INKAPP_DEVICE)
    rt_.mutableState().tlsClockTrusted = true;
#endif
    sendOk();
}

void TransferServer::handleSystemScreen() {
    if (!authorize(services::AuthLevel::kToken, false)) return;
    const uint8_t* data = nullptr;
    size_t bytes = 0u;
    uint16_t width = 0u, height = 0u;
    if (!rt_.screenSnapshot(data, bytes, width, height) || !data || bytes == 0u) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    char header[32];
    const int headerLen = INKSLIP_SNPRINTF_P(header, sizeof(header), INKSLIP_PSTR("P4\n%u %u\n"),
                                        static_cast<unsigned>(width), static_cast<unsigned>(height));
    if (headerLen <= 0 || static_cast<size_t>(headerLen) >= sizeof(header)) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    server_.sendHeader(String(F("Cache-Control")), api::kHeaderCacheControl);
    server_.setContentLength(static_cast<size_t>(headerLen) + bytes);
    server_.send(200, String(F("image/x-portable-bitmap")), String());
    server_.sendContent(header, static_cast<size_t>(headerLen));
    // Canvas stores 1 = white, 0 = black; PBM P4 requires 1 = black, 0 = white.
    uint8_t chunk[128];
    size_t offset = 0u;
    while (offset < bytes) {
        const size_t remaining = bytes - offset;
        const size_t count = remaining < sizeof(chunk) ? remaining : sizeof(chunk);
        for (size_t i = 0; i < count; ++i) {
            chunk[i] = static_cast<uint8_t>(data[offset + i] ^ 0xFFu);
        }
        server_.sendContent(reinterpret_cast<const char*>(chunk), count);
        offset += count;
    }
}

void TransferServer::handleSystemAction() {
    if (!authorize(services::AuthLevel::kToken, true)) return;
    String body = server_.arg(String(F("plain")));
    char action[24];
    if (body.length() == 0u || body.length() > 96u ||
        !services::jsonFindString(body.c_str(), "action", action, sizeof(action))) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    core::Command command{};
    if (strcmp_P(action, PSTR("sleep")) == 0) {
        command = core::Command::sleep(core::SleepReason::kManual);
    } else if (strcmp_P(action, PSTR("reboot")) == 0) {
        command = core::Command::simple(core::CommandType::kReboot);
    } else if (strcmp_P(action, PSTR("exitTransfer")) == 0) {
        command = core::Command::simple(core::CommandType::kExitTransfer);
    } else if (strcmp_P(action, PSTR("storageClear")) == 0) {
        command = core::Command::simple(core::CommandType::kStorageClear);
    } else {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    if (!rt_.commands().push(command)) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    sendOk();
}

void TransferServer::handleCacheClear() {
    if (!authorize(services::AuthLevel::kToken, true)) return;
    if (!rt_.commands().push(core::Command::simple(core::CommandType::kClearCache))) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    sendOk();
}

void TransferServer::handleConfigGet() {
    if (!authorize(services::AuthLevel::kToken, false)) return;
    JsonWriter w;
    beginJson(200, w);
    if (!services::writePublicConfigJson(rt_.config(), w)) {
        endJson(w);
        return;
    }
    endJson(w);
}

void TransferServer::handleConfigPatch() {
    if (!authorize(services::AuthLevel::kToken, true)) return;
    String body = server_.arg(String(F("plain")));
    if (body.length() == 0u || body.length() > 512u) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    auto& ws = rt_.arena().transfer()->beginRequest<runtime::TransferWorkspace::ConfigEdit>();
    auto& scratch = ws.stagedConfig;
    scratch = rt_.config();
    bool suppliedPassword = false;
    if (!services::applyConfigPatchJson(body.c_str(), scratch, &suppliedPassword)) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    const auto& current = rt_.config();
    if (std::strcmp(current.wifiSsid, scratch.wifiSsid) ||
        std::strcmp(current.wifiPassword, scratch.wifiPassword)) {
        auto& fs = *rt_.vfs();
        ws.originalWifiPage = {};
        // Never carry a different network's password into a new SSID.
        const char* pass = suppliedPassword ? scratch.wifiPassword : nullptr;
        // Migrate a config-only network before changing the selected target.
        if ((current.wifiSsid[0] && !history_.remember(fs, current.wifiSsid, current.wifiPassword)) ||
            (scratch.wifiSsid[0] && !history_.remember(fs, scratch.wifiSsid, pass,
                                                      &ws.originalWifiPage))) {
            sendError(api::kErrInternal, api::kErrInternalStatus);
            return;
        }
        if (!scratch.wifiSsid[0]) scratch.wifiPassword[0] = 0;
        else if (!pass) history_.page.entries[history_.page.find(scratch.wifiSsid)].apply(scratch);
        commitWifiConfig(ws);
        return;
    }
    if (!rt_.commands().push(core::Command::simple(core::CommandType::kSaveConfig))) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    rt_.config() = scratch;
    sendOk();
}

void TransferServer::handleConfigReset() {
    if (!authorize(services::AuthLevel::kToken, true)) return;
    if (!rt_.commands().push(core::Command::simple(core::CommandType::kSaveConfig))) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    services::ConfigStore::resetDefaults(rt_.config(), true);
    sendOk();
}

void TransferServer::commitWifiConfig(runtime::TransferWorkspace::ConfigEdit& ws) {
    auto& fs = *rt_.vfs();
    // Signal success only after publication. kApplyConfig only reapplies runtime settings.
    if (!rt_.commands().push(core::Command::simple(core::CommandType::kApplyConfig)) ||
        !services::ConfigStore::save(fs, ws.stagedConfig)) {
        if (ws.originalWifiPage.magic) {
            history_.page = ws.originalWifiPage;
            history_.save(fs);
        }
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    rt_.config() = ws.stagedConfig;
    sendOk();
}

void TransferServer::handleWifiScan() {
    if (!authorize(services::AuthLevel::kToken, false)) return;
    auto* ws = rt_.arena().transfer();
    if (!ws) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    // Requests are serialized. Borrow the transfer buffer only while streaming this list.
    struct Results { WifiManager::ScanNetwork entries[WifiManager::kMaxScanNetworks]; };
    static_assert(sizeof(Results) <= sizeof(ws->ioBuf) && alignof(Results) <= alignof(uint32_t));
    auto* results = new (ws->ioBuf) Results{};
    const auto& networks = results->entries;
    const size_t count = wifi_.scan(results->entries, WifiManager::kMaxScanNetworks);
    JsonWriter w;
    beginJson(200, w);
    w.objectStart();
    w.key(PGM_C(api::kModelWifiScanResponseNetworks));
    w.arrayStart();
    for (size_t i = 0; i < count; ++i) {
        w.objectStart();
        w.key(PGM_C(api::kModelWifiNetworkSsid));
        w.str(networks[i].ssid);
        w.key(PGM_C(api::kModelWifiNetworkRssi));
        w.i32(networks[i].rssi);
        w.key(PGM_C(api::kModelWifiNetworkChannel));
        w.u32(networks[i].channel);
        w.key(PGM_C(api::kModelWifiNetworkEncrypted));
        w.boolean(networks[i].encrypted);
        w.objectEnd();
    }
    w.arrayEnd();
    w.objectEnd();
    endJson(w);
    results->~Results();
}

void TransferServer::handleWifiNetworks() {
    if (!authorize(services::AuthLevel::kToken, false)) return;
    JsonWriter w;
    beginJson(200, w);
    w.objectStart();
    w.key(PGM_C(api::kModelWifiSavedNetworksResponseMaxNetworks));
    w.u32(0);  // Storage-limited, no fixed network count.
    w.key(PGM_C(api::kModelWifiSavedNetworksResponseNetworks));
    w.arrayStart();
    for (uint32_t n = 0; w.ok(); ++n) {
        if (!history_.load(*rt_.vfs(), n)) {
            // Fail the response instead of reporting a partial history as complete.
            server_.client().stop();
            return;
        }
        const auto& page = history_.page;
        const int active = page.find(rt_.config().wifiSsid);
        for (uint8_t i = 0; i < page.count; ++i) {
            w.objectStart();
            w.key(PGM_C(api::kModelWifiSavedNetworkSsid));
            w.str(page.entries[i].ssid);
            w.key(PGM_C(api::kModelWifiSavedNetworkActive));
            w.boolean(active == i);
            w.objectEnd();
        }
        if (!history_.more) break;
        yield();
    }
    w.arrayEnd();
    w.objectEnd();
    endJson(w);
}

void TransferServer::handleWifiSetActive() {
    if (!authorize(services::AuthLevel::kToken, true)) return;
    String body = server_.arg(String(F("plain")));
    char raw[64]{};
    if (body.length() == 0u || body.length() > 160u ||
        !services::jsonFindString(body.c_str(), "ssid", raw, sizeof(raw)) ||
        !services::WifiHistory::validSsid(raw)) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    changeSavedWifi(raw, false);
}

void TransferServer::handleWifiForget() {
    if (!authorize(services::AuthLevel::kToken, true)) return;
    if (!server_.hasArg("ssid")) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    const String arg = server_.arg(String(F("ssid")));
    char ssid[33]{};
    if (arg.length() == 0u || arg.length() >= sizeof(ssid)) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    std::memcpy(ssid, arg.c_str(), arg.length());
    ssid[arg.length()] = '\0';
    if (!services::WifiHistory::validSsid(ssid)) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    changeSavedWifi(ssid, true);
}

void TransferServer::changeSavedWifi(const char* ssid, bool forget) {
    auto& fs = *rt_.vfs();
    if (!history_.locate(fs, ssid)) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    const int slot = history_.page.find(ssid);
    if (slot < 0) {
        sendError(api::kErrNotFound, api::kErrNotFoundStatus);
        return;
    }
    auto& ws = rt_.arena().transfer()->beginRequest<runtime::TransferWorkspace::ConfigEdit>();
    ws.stagedConfig = rt_.config();
    const bool active = std::strcmp(ws.stagedConfig.wifiSsid, ssid) == 0;
    if (forget) {
        ws.originalWifiPage = history_.page;
        if (!history_.erase(fs, slot)) {
            sendError(api::kErrInternal, api::kErrInternalStatus);
            return;
        }
        if (!active) return sendOk();
        ws.stagedConfig.wifiSsid[0] = '\0';
        ws.stagedConfig.wifiPassword[0] = '\0';
    } else {
        if (active) return sendOk();
        ws.originalWifiPage = {};
        history_.page.entries[slot].apply(ws.stagedConfig);
    }
    commitWifiConfig(ws);
}

}  // namespace net
