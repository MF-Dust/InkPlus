#include "utility_screens.h"
#include "utility_screens_internal.h"

#include <cstdio>
#include <cstring>

#include "api_contract_generated.h"
#include "display_time.h"
#include "fhs_paths.h"
#include "progmem.h"
#include "system_bar.h"
#include "utf8.h"
#include "wifi_history.h"

namespace apps {

namespace {
using detail::activeLang;
using detail::formatUtcZone;
}  // namespace

// --- SettingsScreen ---
namespace {
struct SettingsGroupDef {
    services::i18n::StrId titleId;
    const uint8_t* icon16;
    const SettingsScreen::SettingId* items;
    uint8_t count;

    template <size_t N>
    constexpr SettingsGroupDef(services::i18n::StrId title, const uint8_t* icon,
                               const SettingsScreen::SettingId (&entries)[N])
        : titleId(title), icon16(icon), items(entries), count(N) {
        static_assert(N <= 255, "Too many settings in one group");
    }
};

constexpr SettingsScreen::SettingId kGrpReadingItems[] INKSLIP_PROGMEM = {
    SettingsScreen::SettingId::kFontSize,
    SettingsScreen::SettingId::kExternalFont,
    SettingsScreen::SettingId::kUiFont,
    SettingsScreen::SettingId::kLayout,
    SettingsScreen::SettingId::kOrientation,
    SettingsScreen::SettingId::kSystemBar,
    SettingsScreen::SettingId::kKinsoku,
    SettingsScreen::SettingId::kWordWrap,
    SettingsScreen::SettingId::kAutoTurn,
    SettingsScreen::SettingId::kTurnCustom,
};
constexpr SettingsScreen::SettingId kGrpDisplayItems[] INKSLIP_PROGMEM = {
    SettingsScreen::SettingId::kFullCleanEvery,
    SettingsScreen::SettingId::kInvertDisplay,
    SettingsScreen::SettingId::kBatteryDisplay,
    SettingsScreen::SettingId::kBarClock,
    SettingsScreen::SettingId::kBarStorage,
    SettingsScreen::SettingId::kBarNetwork,
    SettingsScreen::SettingId::kBarBattery,
    SettingsScreen::SettingId::kManualClean,
    SettingsScreen::SettingId::kStorageClear,
};
constexpr SettingsScreen::SettingId kGrpTimeItems[] INKSLIP_PROGMEM = {
    SettingsScreen::SettingId::kRegion,
    SettingsScreen::SettingId::kTimeZone,
    SettingsScreen::SettingId::kClockFormat,
    SettingsScreen::SettingId::kClockMinimal,
    SettingsScreen::SettingId::kClockClean,
    SettingsScreen::SettingId::kAutoSync,
    SettingsScreen::SettingId::kWeatherSync,
    SettingsScreen::SettingId::kWeatherInterval,
    SettingsScreen::SettingId::kWeatherStatus,
    SettingsScreen::SettingId::kManualTime,
};
constexpr SettingsScreen::SettingId kGrpPowerItems[] INKSLIP_PROGMEM = {
    SettingsScreen::SettingId::kStandbyMode,
    SettingsScreen::SettingId::kAutoSleep,
    SettingsScreen::SettingId::kLowPowerIdle,
    SettingsScreen::SettingId::kSleepNow,
};
constexpr SettingsScreen::SettingId kGrpSystemItems[] INKSLIP_PROGMEM = {
    SettingsScreen::SettingId::kLanguage,
    SettingsScreen::SettingId::kStartupScreen,
    SettingsScreen::SettingId::kFileManagerMode,
    SettingsScreen::SettingId::kShowSystemFiles,
    SettingsScreen::SettingId::kQuickHold,
    SettingsScreen::SettingId::kRightKeyPin,
    SettingsScreen::SettingId::kRtcChip,
    SettingsScreen::SettingId::kSdEnabled,
    SettingsScreen::SettingId::kSdMaxFreq,
    SettingsScreen::SettingId::kBatteryCal,
    SettingsScreen::SettingId::kClearCache,
    SettingsScreen::SettingId::kHardwareInfo,
    SettingsScreen::SettingId::kSoftwareInfo,
    SettingsScreen::SettingId::kResetDefaults,
};
constexpr SettingsScreen::SettingId kGrpNetworkItems[] INKSLIP_PROGMEM = {
    SettingsScreen::SettingId::kWifiStatus,
    SettingsScreen::SettingId::kWifiConnect,
    SettingsScreen::SettingId::kWifiAutoConnect,
    SettingsScreen::SettingId::kWifiNetwork,
    SettingsScreen::SettingId::kWifiForget,
    SettingsScreen::SettingId::kWifiTransfer,
};

constexpr SettingsGroupDef kSettingsGroups[6] INKSLIP_PROGMEM = {
    {services::i18n::StrId::kSettingsGrpReading, gfx::icons::kType16, kGrpReadingItems},
    {services::i18n::StrId::kSettingsGrpDisplay, gfx::icons::kMonitor16, kGrpDisplayItems},
    {services::i18n::StrId::kSettingsGrpTime, gfx::icons::kClock16, kGrpTimeItems},
    {services::i18n::StrId::kSettingsGrpPower, gfx::icons::kPower16, kGrpPowerItems},
    {services::i18n::StrId::kSettingsGrpSystem, gfx::icons::kCpu16, kGrpSystemItems},
    {services::i18n::StrId::kSettingsGrpNetwork, gfx::icons::kWifi16, kGrpNetworkItems},
};

SettingsGroupDef readSettingsGroup(uint8_t idx) {
    SettingsGroupDef grp{services::i18n::StrId::kSettingsTitle, nullptr, kGrpSystemItems};
    INKSLIP_PGM_MEMCPY(&grp, &kSettingsGroups[idx], sizeof(SettingsGroupDef));
    return grp;
}

SettingsScreen::SettingId readSettingsGroupItem(const SettingsGroupDef& grp, uint16_t index) {
    static_assert(sizeof(SettingsScreen::SettingId) == 1u, "SettingId must be 1 byte for PGM read");
    const uint16_t clamped = index < grp.count ? index : 0u;
    return static_cast<SettingsScreen::SettingId>(
        INKSLIP_PGM_READ_U8(reinterpret_cast<const uint8_t*>(grp.items) + clamped));
}

const char* settingsLayoutLabel(uint8_t layoutVal, services::i18n::Lang lang) {
    using services::i18n::StrId;
    using services::i18n::tr;
    switch (static_cast<services::LayoutPreset>(layoutVal)) {
        case services::LayoutPreset::kCompact: return tr(lang, StrId::kSettingsLayoutCmp);
        case services::LayoutPreset::kComfort: return tr(lang, StrId::kSettingsLayoutCmf);
        case services::LayoutPreset::kLarge: return tr(lang, StrId::kSettingsLayoutLrg);
        case services::LayoutPreset::kStandard:
        default: return tr(lang, StrId::kSettingsLayoutStd);
    }
}

const char* batteryDisplayLabel(uint8_t val, services::i18n::Lang lang) {
    using services::i18n::StrId;
    using services::i18n::tr;
    switch (static_cast<services::BatteryDisplay>(val)) {
        case services::BatteryDisplay::kIcon: return tr(lang, StrId::kSettingsBatteryIcon);
        case services::BatteryDisplay::kPercent: return tr(lang, StrId::kSettingsBatteryPercent);
        case services::BatteryDisplay::kVoltage: return tr(lang, StrId::kSettingsBatteryVoltage);
        default: return tr(lang, StrId::kSettingsBatteryBoth);
    }
}

const char* settingsQuickHoldLabel(uint8_t val, services::i18n::Lang lang) {
    using services::i18n::StrId;
    using services::i18n::tr;
    switch (static_cast<services::QuickHoldAction>(val)) {
        case services::QuickHoldAction::kTransfer: return tr(lang, StrId::kSettingsQuickTransfer);
        case services::QuickHoldAction::kFullClean: return tr(lang, StrId::kSettingsQuickClean);
        case services::QuickHoldAction::kSleep:
        default: return tr(lang, StrId::kSettingsQuickSleep);
    }
}

const char* settingsRightKeyPinLabel(uint8_t val, services::i18n::Lang lang) {
    switch (static_cast<services::RightKeyPin>(val)) {
        case services::RightKeyPin::kGpio3: return "GPIO3";
        case services::RightKeyPin::kGpio5: return "GPIO5";
        case services::RightKeyPin::kAuto:
        default: return services::i18n::tr(lang, services::i18n::StrId::kCommonAuto);
    }
}

const char* settingsSdMaxFreqLabel(uint8_t val, services::i18n::Lang lang) {
    using services::i18n::StrId;
    using services::i18n::tr;
    switch (static_cast<services::SdMaxFrequency>(val)) {
        case services::SdMaxFrequency::k1MHz: return tr(lang, StrId::kSettingsSdFreq1MHz);
        case services::SdMaxFrequency::k400kHz: return tr(lang, StrId::kSettingsSdFreq400kHz);
        case services::SdMaxFrequency::k4MHz:
        default: return tr(lang, StrId::kSettingsSdFreq4MHz);
    }
}

const char* settingsFileManagerModeLabel(uint8_t val, services::i18n::Lang lang) {
    return val == static_cast<uint8_t>(services::FileManagerMode::kSimple)
               ? services::i18n::tr(lang, services::i18n::StrId::kSettingsFmSimple)
               : services::i18n::tr(lang, services::i18n::StrId::kSettingsFmDirectory);
}

const char* resetReasonLabel(services::i18n::Lang lang, uint8_t code) {
    using services::i18n::StrId;
    using services::i18n::tr;
    switch (static_cast<services::ResetReason>(code)) {
        case services::ResetReason::kPowerOn: return tr(lang, StrId::kDeviceRstPower);
        case services::ResetReason::kDeepSleepWake: return tr(lang, StrId::kDeviceRstDeep);
        case services::ResetReason::kSoftwareReset: return tr(lang, StrId::kDeviceRstSoft);
        case services::ResetReason::kWatchdog: return tr(lang, StrId::kDeviceRstWdt);
        case services::ResetReason::kException: return tr(lang, StrId::kDeviceRstExc);
        case services::ResetReason::kExternalReset: return tr(lang, StrId::kDeviceRstExt);
        default: return tr(lang, StrId::kDeviceRstUnknown);
    }
}

void formatMbSize(char* out, size_t cap, uint64_t bytes) {
    const uint32_t mb = static_cast<uint32_t>(bytes / (1024u * 1024u));
    std::snprintf(out, cap, "%lu MB", static_cast<unsigned long>(mb));
}

void openWifiPicker(runtime::ScreenContext& ctx, uint16_t dialogId, int direction = 0) {
    using namespace services::i18n;
    const auto lang = langFromConfig(ctx.config.locale);
    auto& h = (direction ? ctx.arena.wifi() : ctx.arena.acquireWifi())->history;
    bool loaded = direction ? h.load(ctx.vfs, h.number + direction)
                            : h.remember(ctx.vfs, ctx.config.wifiSsid, ctx.config.wifiPassword);
    // Forgetting every entry in a page leaves its record in place for reuse.
    while (loaded && !h.page.count && (direction < 0 ? h.number != 0 : h.more)) {
        loaded = h.load(ctx.vfs, direction < 0 ? h.number - 1 : h.number + 1);
    }
    if (!loaded || (!direction && !h.page.count)) {
        ctx.arena.release();
        ctx.compositor.showToast(tr(lang, loaded ? StrId::kSettingsWifiSetup : StrId::kSettingsWifiNetworkSelectFail),
                                 ctx.state.nowMs);
        return;
    }
    const char* names[services::WifiPage::kSlots + 2];
    static_assert(sizeof(names) / sizeof(names[0]) <= uikit::OptionPicker::kMaxOptions);
    uint8_t count = h.page.count;
    for (uint8_t i = 0; i < count; ++i) names[i] = h.page.entries[i].ssid;
    if (h.more) names[count++] = tr(lang, StrId::kSettingsWifiNext);
    if (h.number) names[count++] = tr(lang, StrId::kSettingsWifiPrev);
    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::OptionPicker>(
        dialogId, tr(lang, StrId::kSettingsWifiNetwork), names, count, h.page.find(ctx.config.wifiSsid)));
}

// Deterministic bounded scan of user/SD external font files (each local buffer <= 256 B).
// Visits (index 1..maxOpts-1, fullPath) for each discovered .rfnt file plus activePath if custom.
template <typename Visitor>
void visitExternalFontCandidates(const vfs::MountTable& vfs, const core::ISdStorage* sdStorage,
                                 const char* activePath, Visitor&& visit) {
    uint8_t idx = 1u;
    bool activeSeen = (!activePath || activePath[0] == '\0');
    core::VfsDirEntry entries[3]{};  // 3 * ~72 B = 216 B (< 256 B stack limit)
    char fullPath[96]{};

    auto scanDir = [&](const char* dir) {
        if (idx >= uikit::OptionPicker::kMaxOptions) return;
        const size_t n = vfs.listDir(dir, entries, 3u);
        for (size_t i = 0; i < n && idx < uikit::OptionPicker::kMaxOptions; ++i) {
            if (entries[i].isDir || !vfs::hasExtensionIgnoreCase(entries[i].name, ".rfnt")) continue;
            if (!vfs::joinPath(dir, entries[i].name, fullPath, sizeof(fullPath))) continue;
            if (!activeSeen && std::strcmp(activePath, fullPath) == 0) activeSeen = true;
            visit(idx, fullPath);
            ++idx;
        }
    };
    scanDir(vfs::kFontsDir);
    if (sdStorage) {
        const uint8_t count = sdStorage->partitionCount();
        for (uint8_t i = 0u; i < count && idx < uikit::OptionPicker::kMaxOptions; ++i) {
            core::PartitionInfo info{};
            if (!sdStorage->partitionAt(i, info) || info.state != core::PartitionState::kMounted) continue;
            char sdFonts[48]{};
            if (std::snprintf(sdFonts, sizeof(sdFonts), "%s/fonts", info.path) > 0) scanDir(sdFonts);
        }
    }
    if (!activeSeen && idx < uikit::OptionPicker::kMaxOptions) {
        visit(idx, activePath);
    }
}
}  // namespace

const char* SettingsScreen::barTitle() const {
    const auto lang = activeLang(cfg_);
    if (infoPage_ == 1u) return services::i18n::tr(lang, services::i18n::StrId::kDeviceHwTitle);
    if (infoPage_ == 2u) return services::i18n::tr(lang, services::i18n::StrId::kDeviceSwTitle);
    if (activeGroup_ >= 0 && activeGroup_ < static_cast<int8_t>(kGroupCount)) {
        return services::i18n::tr(lang, readSettingsGroup(static_cast<uint8_t>(activeGroup_)).titleId);
    }
    return services::i18n::tr(lang, services::i18n::StrId::kSettingsTitle);
}

uint16_t SettingsScreen::activeItemCount() const {
    if (infoPage_ == 1u) return 19u;
    if (infoPage_ == 2u) return 17u;
    if (infoPage_ != 0u) return 0u;
    if (activeGroup_ >= 0 && activeGroup_ < static_cast<int8_t>(kGroupCount)) {
        return readSettingsGroup(static_cast<uint8_t>(activeGroup_)).count;
    }
    return kGroupCount;
}

SettingsScreen::SettingId SettingsScreen::settingAt(uint16_t index) const {
    if (infoPage_ != 0u || activeGroup_ < 0 || activeGroup_ >= static_cast<int8_t>(kGroupCount)) {
        return SettingId::kLanguage;
    }
    const auto grp = readSettingsGroup(static_cast<uint8_t>(activeGroup_));
    return readSettingsGroupItem(grp, index);
}

void SettingsScreen::onEnter(runtime::ScreenContext& ctx) {
    cfg_ = &ctx.config;
    autoTurn_ = &ctx.autoTurn;
    state_ = &ctx.state;
    sdStorage_ = ctx.sdStorage;
    activeGroup_ = -1;
    infoPage_ = 0u;
    savedGroupFocus_ = 0u;
    syncList(ctx.compositor.viewport());
    list_.setSelected(0u);
    refreshInfoStats(ctx);
}

void SettingsScreen::onSuspend(runtime::ScreenContext& ctx) {
    if (ctx.arena.wifi()) ctx.arena.release();
}

void SettingsScreen::onResume(runtime::ScreenContext& ctx) {
    cfg_ = &ctx.config;
    autoTurn_ = &ctx.autoTurn;
    state_ = &ctx.state;
    sdStorage_ = ctx.sdStorage;
    syncList(ctx.compositor.viewport());
    refreshInfoStats(ctx);
}

void SettingsScreen::refreshInfoStats(runtime::ScreenContext& ctx) {
    uptimeSecs_ = ctx.state.nowMs / 1000u;
    services::DiagnosticsSnapshot snap{};
    if (ctx.updateDiagnostics(snap)) {
        resetReason_ = static_cast<uint8_t>(snap.resetReason);
        freeHeapKb_ = snap.memory.freeHeapBytes / 1024u;
        maxBlockKb_ = snap.memory.largestFreeBlockBytes / 1024u;
        minHeapKb_ = snap.memory.minFreeHeapBytes / 1024u;
        stackKb_ = snap.memory.stackHeadroomBytes / 1024u;
        heapValid_ = snap.memory.heapValid;
        stackValid_ = snap.memory.stackValid;
        partialRefreshes_ = snap.partialRefreshes;
        fullRefreshes_ = snap.fullRefreshes;
        panelFailures_ = snap.panelFailures;
        cmdOverflows_ = snap.commandQueueOverflows;
    }

    partCount_ = 0u;
    uint64_t sdTotalBytes = 0u;
    uint64_t sdFreeBytes = 0u;
    if (sdStorage_) {
        sdStorage_->refreshStorageStats();
        partCount_ = sdStorage_->partitionCount();
        const uint8_t limit = partCount_ > 4u ? 4u : partCount_;
        for (uint8_t i = 0u; i < limit; ++i) {
            core::PartitionInfo info{};
            if (sdStorage_->partitionAt(i, info) &&
                info.state == core::PartitionState::kMounted) {
                sdTotalBytes += info.totalBytes;
                sdFreeBytes += info.freeBytes;
            }
        }
    }
    sdTotalMb_ = static_cast<uint32_t>(sdTotalBytes / (1024u * 1024u));
    sdFreeMb_ = static_cast<uint32_t>(sdFreeBytes / (1024u * 1024u));
    const core::StorageStats lfs = ctx.vfs.storageStats("/");
    lfsTotalKb_ = lfs.mounted ? static_cast<uint32_t>(lfs.totalBytes / 1024u) : 0u;
    lfsFreeKb_ = (lfs.mounted && lfs.totalBytes >= lfs.usedBytes)
                     ? static_cast<uint32_t>((lfs.totalBytes - lfs.usedBytes) / 1024u) : 0u;
}

void SettingsScreen::enterInfoPage(uint8_t page, runtime::ScreenContext& ctx) {
    infoPage_ = page;
    list_.configure({}, 0u);
    syncList(ctx.compositor.viewport());
    list_.setSelected(0u);
    refreshInfoStats(ctx);
    ctx.compositor.invalidateFull(false);
}

void SettingsScreen::syncList(core::Rect viewport) {
    lastViewport_ = viewport;
    const int16_t top = compositor::SystemBar::heightFor(viewport);
    const int16_t rowH = uikit::ListView::defaultRowHeightFor(viewport);
    list_.configure({0, top, viewport.w, static_cast<int16_t>(viewport.h - top)},
                    activeItemCount(), rowH);
}

void SettingsScreen::onEvent(const core::Event& ev, runtime::ScreenContext& ctx) {
    cfg_ = &ctx.config;
    autoTurn_ = &ctx.autoTurn;
    state_ = &ctx.state;
    sdStorage_ = ctx.sdStorage;
    const auto lang = activeLang(cfg_);
    using services::i18n::StrId;
    using services::i18n::tr;

    if (infoPage_ != 0u) {
        if (ev.type != core::EventType::kAction) return;
        if (ev.data.action == core::Action::kPrev || ev.data.action == core::Action::kNext) {
            const auto d = list_.moveFocus(ev.data.action == core::Action::kNext ? 1 : -1);
            if (d.changed) ctx.compositor.invalidate(d.damage);
        } else if (ev.data.action == core::Action::kConfirm) {
            refreshInfoStats(ctx);
            ctx.compositor.invalidate(list_.area());
        } else if (ev.data.action == core::Action::kBack) {
            const uint8_t closedPage = infoPage_;
            infoPage_ = 0u;
            activeGroup_ = static_cast<int8_t>(savedGroupFocus_ < kGroupCount ? savedGroupFocus_ : 4u);
            syncList(ctx.compositor.viewport());
            uint16_t target = 0u;
            for (uint16_t i = 0u; i < activeItemCount(); ++i) {
                const SettingId id = settingAt(i);
                if ((closedPage == 1u && id == SettingId::kHardwareInfo) ||
                    (closedPage == 2u && id == SettingId::kSoftwareInfo)) {
                    target = i;
                    break;
                }
            }
            list_.setSelected(target);
            ctx.compositor.invalidateFull(false);
        }
        return;
    }

    auto save = [&]() {
        if (!ctx.commands.push(core::Command::simple(core::CommandType::kSaveConfig))) {
            ctx.compositor.showToast(tr(lang, StrId::kErrorSaveFailed), ctx.state.nowMs);
        }
    };
    auto stepper = [&](uint16_t id, StrId label, int16_t value, int16_t lo, int16_t hi,
                       int16_t step = 1, const char* unit = "") {
        ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::StepperDialog>(
            id, tr(lang, label), value, lo, hi, step, unit));
    };
    if (ev.type == core::EventType::kDialogResult) {
        const int16_t v = ev.data.dialog.value;
        if (ev.data.dialog.requestId == kDlgWifiNetwork) {
            auto* ws = ctx.arena.wifi();
            if (!ws) return;
            const auto& h = ws->history;
            if (ev.data.dialog.accepted && v >= h.page.count) {
                if (h.more && v == h.page.count) openWifiPicker(ctx, kDlgWifiNetwork, 1);
                else if (h.number && v == h.page.count + h.more) openWifiPicker(ctx, kDlgWifiNetwork, -1);
                else ctx.arena.release();
                return;
            }
            if (ev.data.dialog.accepted && v >= 0 && v < h.page.count) {
                wifiActionSlot_ = static_cast<uint8_t>(v);
                const char* targetSsid = h.page.entries[wifiActionSlot_].ssid;
                const bool isSelected = std::strcmp(targetSsid, ctx.config.wifiSsid) == 0;
                const bool isConnected = isSelected && ctx.state.wifiConnected;
                const char* actions[2]{};
                uint8_t actionCount = 0u;
                actions[actionCount++] = tr(lang, isConnected ? StrId::kSettingsWifiDisconnect
                                                              : StrId::kSettingsWifiUseAndConnect);
                actions[actionCount++] = tr(lang, StrId::kSettingsWifiForget);
                ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::OptionPicker>(
                    kDlgWifiAction, targetSsid, actions, actionCount, 0u));
                return;
            }
            ctx.arena.release();
            return;
        }
        if (ev.data.dialog.requestId == kDlgWifiAction) {
            auto* ws = ctx.arena.wifi();
            if (!ws || !ev.data.dialog.accepted) {
                ctx.arena.release();
                return;
            }
            if (wifiActionSlot_ >= ws->history.page.count) {
                ctx.arena.release();
                return;
            }
            const char* targetSsid = ws->history.page.entries[wifiActionSlot_].ssid;
            const bool isConnected =
                std::strcmp(targetSsid, ctx.config.wifiSsid) == 0 && ctx.state.wifiConnected;
            if (v == 0) {
                if (isConnected) {
                    ctx.arena.release();
                    (void)ctx.commands.push(core::Command::simple(core::CommandType::kDisconnectWifi));
                    ctx.compositor.invalidate(ctx.compositor.contentRect());
                    return;
                }
                auto select = core::Command::simple(core::CommandType::kSelectWifi);
                select.appId = core::AppId::kSettings;
                select.arg16 = wifiActionSlot_;
                if (ctx.commands.push(select)) {
                    ctx.compositor.invalidate(ctx.compositor.contentRect());
                    return;
                }
                ctx.arena.release();
                ctx.compositor.showToast(tr(lang, StrId::kSettingsWifiNetworkSelectFail), ctx.state.nowMs);
                return;
            }
            if (v == 1) {
                ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::ConfirmDialog>(
                    kDlgWifiForgetConfirm,
                    tr(lang, StrId::kSettingsWifiForgetTitle),
                    targetSsid,
                    tr(lang, StrId::kCommonCancel),
                    tr(lang, StrId::kSettingsWifiForget)));
                return;
            }
            ctx.arena.release();
            return;
        }
        if (ev.data.dialog.requestId == kDlgWifiForgetConfirm) {
            if (ev.data.dialog.accepted && ctx.arena.wifi()) {
                auto forget = core::Command::simple(core::CommandType::kForgetWifi);
                forget.arg16 = wifiActionSlot_;
                if (ctx.commands.push(forget)) {
                    ctx.compositor.invalidate(ctx.compositor.contentRect());
                    return;
                }
                ctx.compositor.showToast(tr(lang, StrId::kSettingsWifiForgetFail), ctx.state.nowMs);
            }
            ctx.arena.release();
            return;
        }
        if (!ev.data.dialog.accepted) return;
        switch (ev.data.dialog.requestId) {
            case kDlgLanguage:
                if (v >= 0 && v < static_cast<int16_t>(services::i18n::Lang::kCount)) {
                    ctx.config.locale = static_cast<uint8_t>(v);
                    save();
                    ctx.compositor.invalidateFull(false);
                }
                break;
            case kDlgLayout:
                if (v >= 0 && v <= 3 && v != ctx.config.readingLayout) {
                    ctx.config.readingLayout = static_cast<uint8_t>(v);
                    save();
                }
                break;
            case kDlgOrientation:
                if (v >= 0 && v <= 1 && v != ctx.config.readingOrientation) {
                    ctx.config.readingOrientation = static_cast<uint8_t>(v);
                    save();
                }
                break;
            case kDlgStartupScreen:
                if (v >= 0 && v <= 2 && v != ctx.config.startupScreen) {
                    ctx.config.startupScreen = static_cast<uint8_t>(v);
                    save();
                }
                break;
            case kDlgRegion:
                if (v >= 0 && v <= 2 && v != ctx.config.timeRegion) {
                    ctx.config.timeRegion = static_cast<uint8_t>(v);
                    save();
                }
                break;
            case kDlgRtcChip:
                if (v >= 0 && v <= 1 && v != ctx.config.rtcChip) {
                    ctx.config.rtcChip = static_cast<uint8_t>(v);
                    save();
                }
                break;
            case kDlgClockFormat:
                if (v >= 0 && v <= 1) {
                    const bool use12h = v == 1;
                    if (use12h != ctx.config.clock12HourEnabled) {
                        ctx.config.clock12HourEnabled = use12h;
                        save();
                    }
                }
                break;
            case kDlgFontSize:
                if (v >= 0 && static_cast<size_t>(v) < services::kReaderFontSizeCount) {
                    ctx.config.readingFontSizePx = services::kReaderFontSizes[v];
                    ctx.commands.push(core::Command::simple(core::CommandType::kSaveConfig));
                }
                break;
            case kDlgExternalFont:
            case kDlgUiFont: {
                char* targetPath = (ev.data.dialog.requestId == kDlgExternalFont)
                                       ? ctx.config.readingFontPath
                                       : ctx.config.uiFontPath;
                const size_t targetCap = sizeof(ctx.config.readingFontPath);
                if (v == 0) {
                    if (targetPath[0] != '\0') {
                        targetPath[0] = '\0';
                        save();
                    }
                } else if (v > 0) {
                    char picked[sizeof(ctx.config.readingFontPath)]{};
                    visitExternalFontCandidates(ctx.vfs, ctx.sdStorage, targetPath,
                                                [&](uint8_t idx, const char* path) {
                                                    if (static_cast<int16_t>(idx) == v) {
                                                        std::snprintf(picked, sizeof(picked), "%s", path);
                                                    }
                                                });
                    if (picked[0] != '\0' && std::strcmp(targetPath, picked) != 0) {
                        std::snprintf(targetPath, targetCap, "%s", picked);
                        save();
                    }
                }
                break;
            }
            case kDlgFullCleanEvery:
                if (v >= 1 && v <= 100) {
                    ctx.config.fullCleanIntervalPages = static_cast<uint16_t>(v);
                    ctx.commands.push(core::Command::simple(core::CommandType::kSaveConfig));
                }
                break;
            case kDlgStandby:
                if (v >= 0 && v <= 3) {
                    ctx.config.standbyMode = static_cast<uint8_t>(v);
                    ctx.commands.push(core::Command::simple(core::CommandType::kSaveConfig));
                }
                break;
            case kDlgAutoSleep:
                ctx.config.autoSleepMinutes = static_cast<uint16_t>(v >= 0 ? v : 0);
                ctx.commands.push(core::Command::simple(core::CommandType::kSaveConfig));
                break;
            case kDlgTimeZone:
                if (v >= -720 && v <= 840) {
                    ctx.config.utcOffsetMinutes = v;
                    ctx.commands.push(core::Command::simple(core::CommandType::kSaveConfig));
                }
                break;
            case kDlgQuickHold:
                if (v >= 0 && v <= 2) {
                    ctx.config.quickHoldAction = static_cast<uint8_t>(v);
                    ctx.commands.push(core::Command::simple(core::CommandType::kSaveConfig));
                }
                break;
            case kDlgRightKeyPin:
                if (v >= 0 && v <= 2) {
                    ctx.config.rightKeyPin = static_cast<uint8_t>(v);
                    ctx.commands.push(core::Command::simple(core::CommandType::kSaveConfig));
                }
                break;
            case kDlgSdMaxFreq:
                if (v >= 0 && v <= 2) {
                    ctx.config.sdMaxFrequency = static_cast<uint8_t>(v);
                    save();
                }
                break;
            case kDlgFileManagerMode:
                if (v >= 0 && v <= 1) {
                    ctx.config.fileManagerMode = static_cast<uint8_t>(v);
                    save();
                }
                break;
            case kDlgBatteryDisplay:
                if (v >= 0 && v < 4 && v != ctx.config.batteryDisplay) {
                    ctx.config.batteryDisplay = static_cast<uint8_t>(v);
                    if (!ctx.commands.push(core::Command::simple(core::CommandType::kSaveConfig))) {
                        ctx.compositor.showToast(tr(lang, StrId::kErrorSaveFailed), ctx.state.nowMs);
                    }
                }
                break;
            case kDlgBatteryCal:
                if (v >= -500 && v <= 500) {
                    ctx.config.batteryCalibrationMv = v;
                    ctx.commands.push(core::Command::simple(core::CommandType::kSaveConfig));
                }
                break;
            case kDlgClockClean:
                if (v >= 1 && v <= 120 && v != ctx.config.clockFullCleanMinutes) {
                    ctx.config.clockFullCleanMinutes = static_cast<uint8_t>(v);
                    save();
                }
                break;
            case kDlgWeatherInterval: {
                static constexpr uint16_t kIntervals[4] = {30u, 60u, 180u, 360u};
                if (v >= 0 && v < 4 && kIntervals[v] != ctx.config.weatherSyncMinutes) {
                    ctx.config.weatherSyncMinutes = kIntervals[v];
                    save();
                }
                break;
            }
            case kDlgYear:
                editUtc_.year = v;
                stepper(kDlgMonth, StrId::kSettingsMonth, editUtc_.month, 1, 12);
                break;
            case kDlgMonth: {
                editUtc_.month = v;
                const auto day = editUtc_.day;
                editUtc_.day = 31;
                while (editUtc_.day > 28 && !editUtc_.valid()) --editUtc_.day;
                const auto maxDay = editUtc_.day;
                stepper(kDlgDay, StrId::kSettingsDay, day > maxDay ? maxDay : day, 1, maxDay);
                break;
            }
            case kDlgDay:
                editUtc_.day = v;
                stepper(kDlgHour, StrId::kSettingsHour, editUtc_.hour, 0, 23);
                break;
            case kDlgHour:
                editUtc_.hour = v;
                stepper(kDlgMinute, StrId::kSettingsMinute, editUtc_.minute, 0, 59);
                break;
            case kDlgMinute: {
                editUtc_.minute = v;
                editUtc_.second = 0;
                const uint64_t utcSec = services::localToUtcSeconds(ctx.config, editUtc_);
                auto command = core::Command::simple(core::CommandType::kSetUtc);
                command.utcSeconds = utcSec;
                if (utcSec == 0ULL || !ctx.commands.push(command)) {
                    ctx.compositor.showToast(tr(lang, StrId::kSettingsSyncFailed), ctx.state.nowMs);
                }
                break;
            }
            case kDlgTurnCustom:
            case kDlgAutoTurn: {
                if (ev.data.dialog.requestId == kDlgAutoTurn &&
                    (v < 0 || static_cast<size_t>(v) >= services::AutoTurnController::kPresetCount)) break;
                const auto sec = ev.data.dialog.requestId == kDlgTurnCustom
                                     ? v : services::AutoTurnController::kPresets[v];
                if (sec != ctx.config.autoTurnIntervalSeconds && (sec == 0 || (sec >= 10 && sec <= 120 && sec % 5 == 0))) {
                    ctx.config.autoTurnIntervalSeconds = static_cast<uint8_t>(sec);
                    save();
                }
                break;
            }
            case kDlgReset:
                ctx.commands.push(core::Command::simple(core::CommandType::kResetConfig));
                break;
            case kDlgStorageClear:
                ctx.commands.push(core::Command::simple(core::CommandType::kStorageClear));
                break;
            default:
                break;
        }
        ctx.compositor.invalidate(list_.rowRect(list_.selected()));
        return;
    }

    if (ev.type != core::EventType::kAction) return;
    switch (ev.data.action) {
        case core::Action::kPrev: {
            const auto d = list_.moveFocus(-1);
            if (d.changed) ctx.compositor.invalidate(d.damage);
            break;
        }
        case core::Action::kNext: {
            const auto d = list_.moveFocus(1);
            if (d.changed) ctx.compositor.invalidate(d.damage);
            break;
        }
        case core::Action::kConfirm:
            if (activeGroup_ < 0) {
                savedGroupFocus_ = list_.selected();
                activeGroup_ = static_cast<int8_t>(savedGroupFocus_ < kGroupCount ? savedGroupFocus_ : 0u);
                syncList(ctx.compositor.viewport());
                list_.setSelected(0u);
                ctx.compositor.invalidateFull(false);
                break;
            }
            switch (settingAt(list_.selected())) {
                case SettingId::kLanguage: {
                    const uint8_t count = static_cast<uint8_t>(services::i18n::Lang::kCount);
                    const char* langs[4]{};
                    for (uint8_t i = 0; i < count && i < 4u; ++i) {
                        langs[i] = services::i18n::localeNativeName(static_cast<services::i18n::Lang>(i));
                    }
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::OptionPicker>(
                        kDlgLanguage, tr(lang, StrId::kSettingsLanguage), langs, count,
                        ctx.config.locale < count ? ctx.config.locale : 0u));
                    break;
                }
                case SettingId::kFontSize: {
                    const char* sizes[] = {"12px", "14px", "16px", "18px", "20px", "24px"};
                    uint8_t cur = 0;
                    for (uint8_t i = 0; i < services::kReaderFontSizeCount; ++i) {
                        if (services::kReaderFontSizes[i] == ctx.config.readingFontSizePx) cur = i;
                    }
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::OptionPicker>(
                        kDlgFontSize, tr(lang, StrId::kSettingsFontSize), sizes, 6u, cur));
                    break;
                }
                case SettingId::kExternalFont:
                case SettingId::kUiFont: {
                    const bool isReading = (settingAt(list_.selected()) == SettingId::kExternalFont);
                    const char* activePath = isReading ? ctx.config.readingFontPath : ctx.config.uiFontPath;
                    char optBuf[uikit::OptionPicker::kMaxOptions][20]{};
                    const char* opts[uikit::OptionPicker::kMaxOptions]{};
                    gfx::copyUtf8Truncated(optBuf[0], sizeof(optBuf[0]),
                                           tr(lang, StrId::kSettingsFontDefault));
                    opts[0] = optBuf[0];
                    uint8_t count = 1u;
                    uint8_t cur = 0u;
                    visitExternalFontCandidates(ctx.vfs, ctx.sdStorage, activePath,
                                                [&](uint8_t idx, const char* path) {
                                                    if (idx < uikit::OptionPicker::kMaxOptions) {
                                                        gfx::copyUtf8Truncated(optBuf[idx], sizeof(optBuf[idx]),
                                                                               vfs::baseName(path));
                                                        opts[idx] = optBuf[idx];
                                                        if (activePath[0] != '\0' &&
                                                            std::strcmp(activePath, path) == 0) {
                                                            cur = idx;
                                                        }
                                                        if (idx + 1u > count) count = static_cast<uint8_t>(idx + 1u);
                                                    }
                                                });
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::OptionPicker>(
                        isReading ? kDlgExternalFont : kDlgUiFont,
                        tr(lang, isReading ? StrId::kSettingsFont : StrId::kSettingsUiFont),
                        opts, count, cur));
                    break;
                }
                case SettingId::kLayout: {
                    const char* labels[4];
                    for (uint8_t i = 0; i < 4u; ++i) labels[i] = settingsLayoutLabel(i, lang);
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::OptionPicker>(
                        kDlgLayout, tr(lang, StrId::kSettingsLayout), labels, 4u,
                        ctx.config.readingLayout < 4u ? ctx.config.readingLayout : 0u));
                    break;
                }
                case SettingId::kOrientation: {
                    const char* labels[2] = {
                        tr(lang, StrId::kSettingsOrientLand),
                        tr(lang, StrId::kSettingsOrientPort),
                    };
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::OptionPicker>(
                        kDlgOrientation, tr(lang, StrId::kSettingsOrientation), labels, 2u,
                        ctx.config.readingOrientation < 2u ? ctx.config.readingOrientation : 0u));
                    break;
                }
                case SettingId::kSystemBar:
                    ctx.config.readerStatusBarEnabled = !ctx.config.readerStatusBarEnabled;
                    save();
                    ctx.compositor.invalidate(list_.rowRect(list_.selected()));
                    break;
                case SettingId::kKinsoku:
                    ctx.config.kinsokuEnabled = !ctx.config.kinsokuEnabled;
                    save();
                    ctx.compositor.invalidate(list_.rowRect(list_.selected()));
                    break;
                case SettingId::kWordWrap:
                    ctx.config.asciiWordWrapEnabled = !ctx.config.asciiWordWrapEnabled;
                    save();
                    ctx.compositor.invalidate(list_.rowRect(list_.selected()));
                    break;
                case SettingId::kFullCleanEvery:
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::StepperDialog>(
                        kDlgFullCleanEvery, tr(lang, StrId::kSettingsFullClean),
                        static_cast<int16_t>(ctx.config.fullCleanIntervalPages), 1, 100, 5, "p"));
                    break;
                case SettingId::kInvertDisplay:
                    ctx.config.invertDisplayEnabled = !ctx.config.invertDisplayEnabled;
                    save();
                    ctx.compositor.invalidate(list_.rowRect(list_.selected()));
                    break;
                case SettingId::kBatteryDisplay: {
                    const char* labels[4];
                    for (uint8_t i = 0; i < 4; ++i) labels[i] = batteryDisplayLabel(i, lang);
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::OptionPicker>(
                        kDlgBatteryDisplay, tr(lang, StrId::kSettingsBatteryDisplay),
                        labels, 4u, ctx.config.batteryDisplay));
                    break;
                }
                case SettingId::kSleepNow:
                    if (!ctx.commands.push(core::Command::sleep(core::SleepReason::kManual))) {
                        ctx.compositor.showToast(tr(lang, StrId::kErrorStandbyFailed), ctx.state.nowMs);
                    }
                    break;
                case SettingId::kManualClean:
                    ctx.commands.push(core::Command::simple(core::CommandType::kFullRefresh));
                    ctx.compositor.showToast(tr(lang, StrId::kSettingsManualCleanDone),
                                             ctx.state.nowMs, 1500u);
                    break;
                case SettingId::kStandbyMode: {
                    const char* modes[] = {
                        tr(lang, StrId::kSettingsStandbyCard),
                        tr(lang, StrId::kSettingsStandbyFreeze),
                        tr(lang, StrId::kSettingsStandbyMemo),
                        tr(lang, StrId::kSettingsStandbyWallpaper),
                    };
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::OptionPicker>(
                        kDlgStandby, tr(lang, StrId::kSettingsStandbyMode), modes, 4u, ctx.config.standbyMode));
                    break;
                }
                case SettingId::kAutoSleep:
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::StepperDialog>(
                        kDlgAutoSleep, tr(lang, StrId::kSettingsAutoSleep),
                        static_cast<int16_t>(ctx.config.autoSleepMinutes), 0, 120, 5, "min"));
                    break;
                case SettingId::kLowPowerIdle:
                    ctx.config.lowPowerIdleEnabled = !ctx.config.lowPowerIdleEnabled;
                    save();
                    ctx.compositor.invalidate(list_.rowRect(list_.selected()));
                    break;
                case SettingId::kTimeZone:
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::StepperDialog>(
                        kDlgTimeZone, tr(lang, StrId::kSettingsTimeZone),
                        ctx.config.utcOffsetMinutes, -720, 840, 30, "",
                        uikit::StepperFormat::kUtcOffset));
                    break;
                case SettingId::kQuickHold: {
                    const char* actions[] = {
                        tr(lang, StrId::kSettingsQuickSleep),
                        tr(lang, StrId::kSettingsQuickTransfer),
                        tr(lang, StrId::kSettingsQuickClean),
                    };
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::OptionPicker>(
                        kDlgQuickHold, tr(lang, StrId::kSettingsQuickHold), actions, 3u,
                        ctx.config.quickHoldAction < 3u ? ctx.config.quickHoldAction : 0u));
                    break;
                }
                case SettingId::kRightKeyPin: {
                    const char* pins[] = {
                        tr(lang, StrId::kCommonAuto),
                        "GPIO3",
                        "GPIO5",
                    };
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::OptionPicker>(
                        kDlgRightKeyPin, tr(lang, StrId::kSettingsRightKeyPin), pins, 3u,
                        ctx.config.rightKeyPin < 3u ? ctx.config.rightKeyPin : 0u));
                    break;
                }
                case SettingId::kRtcChip: {
                    const char* chips[2] = {"BL8025T", "RX8025T"};
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::OptionPicker>(
                        kDlgRtcChip, tr(lang, StrId::kSettingsRtcChip), chips, 2u,
                        ctx.config.rtcChip < 2u ? ctx.config.rtcChip : 0u));
                    break;
                }
                case SettingId::kSdEnabled:
                    ctx.config.sdEnabled = !ctx.config.sdEnabled;
                    save();
                    ctx.compositor.invalidate(list_.rowRect(list_.selected()));
                    break;
                case SettingId::kSdMaxFreq: {
                    const char* freqs[] = {
                        tr(lang, StrId::kSettingsSdFreq4MHz),
                        tr(lang, StrId::kSettingsSdFreq1MHz),
                        tr(lang, StrId::kSettingsSdFreq400kHz),
                    };
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::OptionPicker>(
                        kDlgSdMaxFreq, tr(lang, StrId::kSettingsSdMaxFreq), freqs, 3u,
                        ctx.config.sdMaxFrequency < 3u ? ctx.config.sdMaxFrequency : 0u));
                    break;
                }
                case SettingId::kWifiNetwork:
                    openWifiPicker(ctx, kDlgWifiNetwork);
                    break;
                case SettingId::kWifiStatus: {
                    char msg[64]{};
                    if (ctx.state.wifiConnected) {
                        if (ctx.state.wifiIp[0]) {
                            std::snprintf(msg, sizeof(msg), "%s %s (%ddBm)",
                                          ctx.config.wifiSsid[0] ? ctx.config.wifiSsid
                                                                 : tr(lang, StrId::kSettingsWifiConnected),
                                          ctx.state.wifiIp, static_cast<int>(ctx.state.wifiRssi));
                        } else {
                            std::snprintf(msg, sizeof(msg), "%s",
                                          ctx.config.wifiSsid[0] ? ctx.config.wifiSsid
                                                                 : tr(lang, StrId::kSettingsWifiConnected));
                        }
                    } else if (ctx.state.wifiConnecting) {
                        std::snprintf(msg, sizeof(msg), "%s", tr(lang, StrId::kSettingsWifiConnecting));
                    } else {
                        std::snprintf(msg, sizeof(msg), "%s", tr(lang, StrId::kSettingsWifiNotConnected));
                    }
                    ctx.compositor.showToast(msg, ctx.state.nowMs, 2400u);
                    break;
                }
                case SettingId::kWifiConnect:
                    if (ctx.state.wifiConnected || ctx.state.wifiConnecting) {
                        (void)ctx.commands.push(core::Command::simple(core::CommandType::kDisconnectWifi));
                    } else {
                        (void)ctx.commands.push(core::Command::simple(core::CommandType::kConnectWifi));
                    }
                    ctx.compositor.invalidate(ctx.compositor.contentRect());
                    break;
                case SettingId::kWifiAutoConnect:
                    ctx.config.wifiAutoConnectEnabled = !ctx.config.wifiAutoConnectEnabled;
                    save();
                    ctx.compositor.invalidate(list_.rowRect(list_.selected()));
                    break;
                case SettingId::kWifiForget: {
                    if (ctx.config.wifiSsid[0] == '\0') {
                        ctx.compositor.showToast(tr(lang, StrId::kSettingsWifiNetworkNone), ctx.state.nowMs);
                        break;
                    }
                    auto& h = ctx.arena.acquireWifi()->history;
                    if (!h.locate(ctx.vfs, ctx.config.wifiSsid)) {
                        ctx.arena.release();
                        ctx.compositor.showToast(tr(lang, StrId::kSettingsWifiForgetFail), ctx.state.nowMs);
                        break;
                    }
                    const int slot = h.page.find(ctx.config.wifiSsid);
                    if (slot < 0) {
                        ctx.arena.release();
                        ctx.compositor.showToast(tr(lang, StrId::kSettingsWifiNetworkNone), ctx.state.nowMs);
                        break;
                    }
                    wifiActionSlot_ = static_cast<uint8_t>(slot);
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::ConfirmDialog>(
                        kDlgWifiForgetConfirm,
                        tr(lang, StrId::kSettingsWifiForgetTitle),
                        ctx.config.wifiSsid,
                        tr(lang, StrId::kCommonCancel),
                        tr(lang, StrId::kSettingsWifiForget)));
                    break;
                }
                case SettingId::kWifiTransfer:
                    (void)ctx.commands.push(core::Command::simple(core::CommandType::kEnterTransfer));
                    break;
                case SettingId::kFileManagerMode: {
                    const char* modes[] = {
                        tr(lang, StrId::kSettingsFmDirectory),
                        tr(lang, StrId::kSettingsFmSimple),
                    };
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::OptionPicker>(
                        kDlgFileManagerMode, tr(lang, StrId::kSettingsFileManagerMode), modes, 2u,
                        ctx.config.fileManagerMode < 2u
                            ? ctx.config.fileManagerMode
                            : static_cast<uint8_t>(services::FileManagerMode::kSimple)));
                    break;
                }
                case SettingId::kShowSystemFiles:
                    ctx.config.showSystemFilesEnabled = !ctx.config.showSystemFilesEnabled;
                    save();
                    ctx.compositor.invalidate(list_.rowRect(list_.selected()));
                    break;
                case SettingId::kBatteryCal:
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::StepperDialog>(
                        kDlgBatteryCal, tr(lang, StrId::kSettingsBatteryCal),
                        ctx.config.batteryCalibrationMv, -500, 500, 10, "mV",
                        uikit::StepperFormat::kSigned));
                    break;
                case SettingId::kBarClock:
                    ctx.config.systemBarClockEnabled = !ctx.config.systemBarClockEnabled;
                    save();
                    ctx.compositor.invalidate(list_.rowRect(list_.selected()));
                    break;
                case SettingId::kBarStorage:
                    ctx.config.systemBarSdEnabled = !ctx.config.systemBarSdEnabled;
                    save();
                    ctx.compositor.invalidate(list_.rowRect(list_.selected()));
                    break;
                case SettingId::kBarNetwork:
                    ctx.config.systemBarNetworkEnabled = !ctx.config.systemBarNetworkEnabled;
                    save();
                    ctx.compositor.invalidate(list_.rowRect(list_.selected()));
                    break;
                case SettingId::kBarBattery:
                    ctx.config.systemBarBatteryEnabled = !ctx.config.systemBarBatteryEnabled;
                    save();
                    ctx.compositor.invalidate(list_.rowRect(list_.selected()));
                    break;
                case SettingId::kClockFormat: {
                    const char* formats[2] = {"24h", "12h"};
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::OptionPicker>(
                        kDlgClockFormat, tr(lang, StrId::kSettingsClockFormat), formats, 2u,
                        ctx.config.clock12HourEnabled ? 1u : 0u));
                    break;
                }
                case SettingId::kClockMinimal:
                    ctx.config.clockMinimalEnabled = !ctx.config.clockMinimalEnabled;
                    save();
                    ctx.compositor.invalidate(list_.rowRect(list_.selected()));
                    break;
                case SettingId::kAutoSync:
                    ctx.config.autoTimeSyncEnabled = !ctx.config.autoTimeSyncEnabled;
                    save();
                    ctx.compositor.invalidate(list_.rowRect(list_.selected()));
                    break;
                case SettingId::kWeatherSync:
                    ctx.config.weatherSyncEnabled = !ctx.config.weatherSyncEnabled;
                    save();
                    ctx.compositor.invalidate(list_.rowRect(list_.selected()));
                    break;
                case SettingId::kWeatherInterval: {
                    const char* opts[4] = {"30m", "60m", "180m", "360m"};
                    uint8_t cur = 1u;
                    if (ctx.config.weatherSyncMinutes <= 30u) cur = 0u;
                    else if (ctx.config.weatherSyncMinutes <= 60u) cur = 1u;
                    else if (ctx.config.weatherSyncMinutes <= 180u) cur = 2u;
                    else cur = 3u;
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::OptionPicker>(
                        kDlgWeatherInterval, tr(lang, StrId::kWeatherTitle), opts, 4u, cur));
                    break;
                }
                case SettingId::kWeatherStatus:
                    ctx.commands.push(core::Command::syncWeather(true));
                    break;
                case SettingId::kManualTime: {
                    const telemetry::DateTime local =
                        ctx.state.timeValid ? services::localTime(ctx.config, ctx.state.utcSeconds)
                                            : telemetry::DateTime{2026, 1, 1};
                    editUtc_ = local.valid() ? local : telemetry::DateTime{2026, 1, 1};
                    stepper(kDlgYear, StrId::kSettingsYear, editUtc_.year, 2020, 2099);
                    break;
                }
                case SettingId::kTurnCustom:
                    stepper(kDlgTurnCustom, StrId::kSettingsTurnCustom,
                            ctx.config.autoTurnIntervalSeconds ? ctx.config.autoTurnIntervalSeconds : 15, 10, 120, 5, "s");
                    break;
                case SettingId::kClockClean:
                    stepper(kDlgClockClean, StrId::kSettingsClockClean, ctx.config.clockFullCleanMinutes,
                            1, 120, 1, "min");
                    break;
                case SettingId::kRegion: {
                    const char* regions[3] = {
                        tr(lang, StrId::kSettingsFixed),
                        tr(lang, StrId::kSettingsShanghai),
                        tr(lang, StrId::kSettingsBerlin),
                    };
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::OptionPicker>(
                        kDlgRegion, tr(lang, StrId::kSettingsRegion), regions, 3u,
                        ctx.config.timeRegion < 3u ? ctx.config.timeRegion : 0u));
                    break;
                }
                case SettingId::kStartupScreen: {
                    const char* modes[3] = {
                        tr(lang, StrId::kSettingsStartupLauncher),
                        tr(lang, StrId::kSettingsStartupReader),
                        tr(lang, StrId::kSettingsStartupLast),
                    };
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::OptionPicker>(
                        kDlgStartupScreen, tr(lang, StrId::kSettingsStartupScreen), modes, 3u,
                        ctx.config.startupScreen < 3u ? ctx.config.startupScreen : 0u));
                    break;
                }
                case SettingId::kAutoTurn: {
                    char optBuf[services::AutoTurnController::kPresetCount][16]{};
                    const char* opts[services::AutoTurnController::kPresetCount]{};
                    uint8_t cur = 0u;
                    const uint16_t curSec = ctx.autoTurn.intervalSeconds();
                    for (size_t i = 0; i < services::AutoTurnController::kPresetCount; ++i) {
                        const uint16_t sec = services::AutoTurnController::kPresets[i];
                        if (sec == 0u) {
                            std::snprintf(optBuf[i], sizeof(optBuf[i]), "%s", tr(lang, StrId::kCommonOff));
                        } else {
                            std::snprintf(optBuf[i], sizeof(optBuf[i]), tr(lang, StrId::kCommonSecondsFmt),
                                          static_cast<unsigned>(sec));
                        }
                        opts[i] = optBuf[i];
                        if (sec == curSec) cur = static_cast<uint8_t>(i);
                    }
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::OptionPicker>(
                        kDlgAutoTurn, tr(lang, StrId::kSettingsAutoTurn), opts,
                        static_cast<uint8_t>(services::AutoTurnController::kPresetCount), cur));
                    break;
                }
                case SettingId::kClearCache:
                    ctx.commands.push(core::Command::simple(core::CommandType::kClearCache));
                    break;
                case SettingId::kStorageClear:
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::ConfirmDialog>(
                        kDlgStorageClear, tr(lang, StrId::kSettingsStorageClearTitle),
                        tr(lang, StrId::kSettingsStorageClearMsg),
                        tr(lang, StrId::kCommonCancel), tr(lang, StrId::kSettingsStorageClearOk), false,
                        gfx::icons::kEraser16));
                    break;
                case SettingId::kResetDefaults:
                    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::ConfirmDialog>(
                        kDlgReset, tr(lang, StrId::kSettingsResetTitle), tr(lang, StrId::kSettingsResetMsg),
                        tr(lang, StrId::kCommonCancel), tr(lang, StrId::kSettingsResetOk), false,
                        gfx::icons::kRotateCcw16));
                    break;
                case SettingId::kHardwareInfo:
                    enterInfoPage(1u, ctx);
                    break;
                case SettingId::kSoftwareInfo:
                    enterInfoPage(2u, ctx);
                    break;
            }
            break;
        case core::Action::kBack:
            if (activeGroup_ >= 0) {
                activeGroup_ = -1;
                syncList(ctx.compositor.viewport());
                list_.setSelected(savedGroupFocus_);
                ctx.compositor.invalidateFull(false);
            } else {
                ctx.commands.push(core::Command::simple(core::CommandType::kPopScreen));
            }
            break;
        default:
            break;
    }
}

void SettingsScreen::render(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                            core::Rect viewport, core::Rect damage) {
    if (viewport != lastViewport_) syncList(viewport);
    const auto lang = activeLang(cfg_);
    using services::i18n::StrId;
    using services::i18n::tr;
    if (infoPage_ != 0u) {
        // Buffers must outlive the lambda call: ListView::drawRow dereferences the returned pointers
        // after the fetch callback has returned.
        char valBuf[40] = {};
        char auxBuf[32] = {};
        list_.render(canvas, font, damage, [&](uint16_t idx) -> uikit::ListItemView {
            return infoItem(idx, valBuf, sizeof(valBuf), auxBuf, sizeof(auxBuf));
        });
        return;
    }

    char valBuf[36] = {};

    if (activeGroup_ < 0) {
        list_.render(canvas, font, damage, [&](uint16_t idx) -> uikit::ListItemView {
            const auto grp = readSettingsGroup(static_cast<uint8_t>(idx < kGroupCount ? idx : 0u));
            valBuf[0] = '\0';
            switch (idx) {
                case 0:
                    std::snprintf(valBuf, sizeof(valBuf), "%upx / %s",
                                  static_cast<unsigned>(cfg_ ? cfg_->readingFontSizePx : 12u),
                                  settingsLayoutLabel(cfg_ ? cfg_->readingLayout : 0u, lang));
                    break;
                case 1:
                    std::snprintf(valBuf, sizeof(valBuf), tr(lang, StrId::kCommonEveryPagesFmt),
                                  static_cast<unsigned>(cfg_ ? cfg_->fullCleanIntervalPages : 10u));
                    break;
                case 2:
                    if (cfg_ && cfg_->timeRegion != static_cast<uint8_t>(services::TimeRegion::kFixed)) {
                        const bool shanghai = cfg_->timeRegion == static_cast<uint8_t>(services::TimeRegion::kShanghai);
                        std::snprintf(valBuf, sizeof(valBuf), "%s",
                                      tr(lang, shanghai ? StrId::kSettingsShanghai : StrId::kSettingsBerlin));
                    } else {
                        formatUtcZone(valBuf, sizeof(valBuf), cfg_ ? cfg_->utcOffsetMinutes : 0);
                    }
                    break;
                case 3: {
                    const uint16_t mins = cfg_ ? cfg_->autoSleepMinutes : 10u;
                    if (mins == 0u) {
                        std::snprintf(valBuf, sizeof(valBuf), "%s", tr(lang, StrId::kCommonOff));
                    } else {
                        std::snprintf(valBuf, sizeof(valBuf), tr(lang, StrId::kCommonMinutesFmt),
                                      static_cast<unsigned>(mins));
                    }
                    break;
                }
                case 4:
                    std::snprintf(valBuf, sizeof(valBuf), "%s", services::i18n::localeNativeName(lang));
                    break;
                case 5:
                default:
                    if (state_ && state_->wifiConnected) {
                        std::snprintf(valBuf, sizeof(valBuf), "%s",
                                      cfg_ && cfg_->wifiSsid[0] ? cfg_->wifiSsid
                                                                : tr(lang, StrId::kSettingsWifiConnected));
                    } else if (state_ && state_->wifiConnecting) {
                        std::snprintf(valBuf, sizeof(valBuf), "%s", tr(lang, StrId::kSettingsWifiConnecting));
                    } else {
                        std::snprintf(valBuf, sizeof(valBuf), "%s", tr(lang, StrId::kSettingsWifiNotConnected));
                    }
                    break;
            }
            return uikit::ListItemView::navigation(tr(lang, grp.titleId), valBuf, grp.icon16);
        });
        return;
    }

    list_.render(canvas, font, damage, [&](uint16_t idx) -> uikit::ListItemView {
        valBuf[0] = '\0';
        switch (settingAt(idx)) {
            case SettingId::kLanguage:
                return uikit::ListItemView::selector(tr(lang, StrId::kSettingsLanguage),
                                                     services::i18n::localeNativeName(lang),
                                                     gfx::icons::kGlobe16);
            case SettingId::kFontSize:
                std::snprintf(valBuf, sizeof(valBuf), tr(lang, StrId::kCommonFontSizeFmt),
                              static_cast<unsigned>(cfg_ ? cfg_->readingFontSizePx : 12u));
                return uikit::ListItemView::selector(tr(lang, StrId::kSettingsFontSize), valBuf,
                                                     gfx::icons::kType16);
            case SettingId::kExternalFont:
                if (cfg_ && cfg_->readingFontPath[0] != '\0') {
                    gfx::copyUtf8Truncated(valBuf, sizeof(valBuf), vfs::baseName(cfg_->readingFontPath));
                } else {
                    gfx::copyUtf8Truncated(valBuf, sizeof(valBuf), tr(lang, StrId::kSettingsFontDefault));
                }
                return uikit::ListItemView::selector(tr(lang, StrId::kSettingsFont), valBuf,
                                                     gfx::icons::kType16);
            case SettingId::kUiFont:
                if (cfg_ && cfg_->uiFontPath[0] != '\0') {
                    gfx::copyUtf8Truncated(valBuf, sizeof(valBuf), vfs::baseName(cfg_->uiFontPath));
                } else {
                    gfx::copyUtf8Truncated(valBuf, sizeof(valBuf), tr(lang, StrId::kSettingsFontDefault));
                }
                return uikit::ListItemView::selector(tr(lang, StrId::kSettingsUiFont), valBuf,
                                                     gfx::icons::kType16);
            case SettingId::kLayout:
                return uikit::ListItemView::selector(
                    tr(lang, StrId::kSettingsLayout),
                    settingsLayoutLabel(cfg_ ? cfg_->readingLayout : 0u, lang),
                    gfx::icons::kList16);
            case SettingId::kOrientation:
                return uikit::ListItemView::selector(
                    tr(lang, StrId::kSettingsOrientation),
                    (cfg_ && cfg_->readingOrientation == 1u) ? tr(lang, StrId::kSettingsOrientPort)
                                                             : tr(lang, StrId::kSettingsOrientLand),
                    gfx::icons::kRotateCcw16);
            case SettingId::kSystemBar:
                return uikit::ListItemView::toggle(tr(lang, StrId::kSettingsSystemBar),
                                                   cfg_ && cfg_->readerStatusBarEnabled,
                                                   gfx::icons::kList16);
            case SettingId::kKinsoku:
                return uikit::ListItemView::toggle(tr(lang, StrId::kSettingsKinsoku),
                                                   cfg_ && cfg_->kinsokuEnabled,
                                                   gfx::icons::kType16);
            case SettingId::kWordWrap: {
                const bool keep = cfg_ && cfg_->asciiWordWrapEnabled;
                return uikit::ListItemView::toggle(
                    tr(lang, StrId::kSettingsWordWrap), keep, gfx::icons::kType16,
                    keep ? tr(lang, StrId::kSettingsWordKeep)
                         : tr(lang, StrId::kSettingsWordSplit));
            }
            case SettingId::kFullCleanEvery:
                std::snprintf(valBuf, sizeof(valBuf), tr(lang, StrId::kCommonPagesFmt),
                              static_cast<unsigned>(cfg_ ? cfg_->fullCleanIntervalPages : 10u));
                return uikit::ListItemView::stepper(tr(lang, StrId::kSettingsFullClean), valBuf,
                                                    gfx::icons::kRefreshCw16);
            case SettingId::kInvertDisplay:
                return uikit::ListItemView::toggle(tr(lang, StrId::kSettingsInvertDisplay),
                                                   cfg_ && cfg_->invertDisplayEnabled,
                                                   gfx::icons::kMoon16);
            case SettingId::kManualClean:
                return uikit::ListItemView::action(tr(lang, StrId::kSettingsManualClean),
                                                   tr(lang, StrId::kCommonRun),
                                                   gfx::icons::kEraser16);
            case SettingId::kBatteryDisplay:
                return uikit::ListItemView::selector(
                    tr(lang, StrId::kSettingsBatteryDisplay),
                    batteryDisplayLabel(cfg_ ? cfg_->batteryDisplay : 0u, lang),
                    gfx::icons::kBattery16);
            case SettingId::kSleepNow:
                return uikit::ListItemView::action(tr(lang, StrId::kSettingsSleepNow),
                                                   tr(lang, StrId::kCommonRun),
                                                   gfx::icons::kMoon16);
            case SettingId::kStandbyMode: {
                const StrId modeIds[4] = {
                    StrId::kSettingsStandbyCard, StrId::kSettingsStandbyFreeze,
                    StrId::kSettingsStandbyMemo, StrId::kSettingsStandbyWallpaper,
                };
                const uint8_t m = (cfg_ && cfg_->standbyMode < 4u) ? cfg_->standbyMode : 0u;
                return uikit::ListItemView::selector(tr(lang, StrId::kSettingsStandbyMode),
                                                     tr(lang, modeIds[m]), gfx::icons::kImage16);
            }
            case SettingId::kAutoSleep: {
                const uint16_t mins = cfg_ ? cfg_->autoSleepMinutes : 10u;
                if (mins == 0u) {
                    return uikit::ListItemView::stepper(tr(lang, StrId::kSettingsAutoSleep),
                                                        tr(lang, StrId::kCommonOff),
                                                        gfx::icons::kClock16);
                }
                std::snprintf(valBuf, sizeof(valBuf), tr(lang, StrId::kCommonMinutesFmt),
                              static_cast<unsigned>(mins));
                return uikit::ListItemView::stepper(tr(lang, StrId::kSettingsAutoSleep), valBuf,
                                                    gfx::icons::kClock16);
            }
            case SettingId::kLowPowerIdle:
                return uikit::ListItemView::toggle(tr(lang, StrId::kSettingsLowPowerIdle),
                                                   cfg_ && cfg_->lowPowerIdleEnabled,
                                                   gfx::icons::kPower16);
            case SettingId::kTimeZone:
                formatUtcZone(valBuf, sizeof(valBuf), cfg_ ? cfg_->utcOffsetMinutes : 0);
                return uikit::ListItemView::stepper(tr(lang, StrId::kSettingsTimeZone), valBuf,
                                                    gfx::icons::kClock16);
            case SettingId::kQuickHold:
                return uikit::ListItemView::selector(
                    tr(lang, StrId::kSettingsQuickHold),
                    settingsQuickHoldLabel(cfg_ ? cfg_->quickHoldAction : 0u, lang),
                    gfx::icons::kPower16);
            case SettingId::kRightKeyPin:
                return uikit::ListItemView::selector(
                    tr(lang, StrId::kSettingsRightKeyPin),
                    settingsRightKeyPinLabel(cfg_ ? cfg_->rightKeyPin : 0u, lang),
                    gfx::icons::kCpu16);
            case SettingId::kRtcChip:
                return uikit::ListItemView::selector(
                    tr(lang, StrId::kSettingsRtcChip),
                    (cfg_ && cfg_->rtcChip == 1u) ? "RX8025T" : "BL8025T",
                    gfx::icons::kClock16);
            case SettingId::kSdEnabled:
                return uikit::ListItemView::toggle(tr(lang, StrId::kSettingsSdEnabled),
                                                   cfg_ && cfg_->sdEnabled,
                                                   gfx::icons::kHardDrive16);
            case SettingId::kSdMaxFreq:
                return uikit::ListItemView::selector(
                    tr(lang, StrId::kSettingsSdMaxFreq),
                    settingsSdMaxFreqLabel(cfg_ ? cfg_->sdMaxFrequency : 0u, lang),
                    gfx::icons::kGauge16);
            case SettingId::kWifiNetwork:
                return uikit::ListItemView::navigation(
                    tr(lang, StrId::kSettingsWifiNetwork),
                    cfg_ && cfg_->wifiSsid[0] ? cfg_->wifiSsid : tr(lang, StrId::kSettingsWifiNetworkNone),
                    gfx::icons::kWifi16);
            case SettingId::kWifiStatus:
                if (state_ && state_->wifiConnected) {
                    if (state_->wifiIp[0]) {
                        std::snprintf(valBuf, sizeof(valBuf), "%s", state_->wifiIp);
                    } else {
                        std::snprintf(valBuf, sizeof(valBuf), "%s", tr(lang, StrId::kSettingsWifiConnected));
                    }
                    return uikit::ListItemView::statusBadge(tr(lang, StrId::kSettingsWifiStatus),
                                                            valBuf, gfx::icons::kWifi16);
                }
                if (state_ && state_->wifiConnecting) {
                    return uikit::ListItemView::statusBadge(tr(lang, StrId::kSettingsWifiStatus),
                                                            tr(lang, StrId::kSettingsWifiConnecting),
                                                            gfx::icons::kWifi16);
                }
                return uikit::ListItemView::plain(tr(lang, StrId::kSettingsWifiStatus),
                                                  tr(lang, StrId::kSettingsWifiNotConnected),
                                                  gfx::icons::kWifi16);
            case SettingId::kWifiConnect:
                if (state_ && (state_->wifiConnected || state_->wifiConnecting)) {
                    return uikit::ListItemView::action(tr(lang, StrId::kSettingsWifiDisconnect),
                                                       tr(lang, StrId::kCommonRun),
                                                       gfx::icons::kWifi16);
                }
                return uikit::ListItemView::action(tr(lang, StrId::kSettingsWifiConnect),
                                                   tr(lang, StrId::kCommonRun),
                                                   gfx::icons::kWifi16);
            case SettingId::kWifiAutoConnect:
                return uikit::ListItemView::toggle(tr(lang, StrId::kSettingsWifiAutoConnect),
                                                   cfg_ && cfg_->wifiAutoConnectEnabled,
                                                   gfx::icons::kRefreshCw16);
            case SettingId::kWifiForget:
                return uikit::ListItemView::action(
                    tr(lang, StrId::kSettingsWifiForget),
                    cfg_ && cfg_->wifiSsid[0] ? cfg_->wifiSsid : tr(lang, StrId::kSettingsWifiNetworkNone),
                    gfx::icons::kTrash16);
            case SettingId::kWifiTransfer:
                return uikit::ListItemView::navigation(tr(lang, StrId::kSettingsWifiTransfer),
                                                       nullptr, gfx::icons::kGlobe16);
            case SettingId::kFileManagerMode:
                return uikit::ListItemView::selector(
                    tr(lang, StrId::kSettingsFileManagerMode),
                    settingsFileManagerModeLabel(
                        cfg_ ? cfg_->fileManagerMode
                             : static_cast<uint8_t>(services::FileManagerMode::kSimple),
                        lang),
                    gfx::icons::kFolder16);
            case SettingId::kShowSystemFiles:
                return uikit::ListItemView::toggle(tr(lang, StrId::kSettingsShowSystemFiles),
                                                   cfg_ && cfg_->showSystemFilesEnabled,
                                                   gfx::icons::kFolder16);
            case SettingId::kBatteryCal: {
                const int16_t mv = cfg_ ? cfg_->batteryCalibrationMv : 0;
                std::snprintf(valBuf, sizeof(valBuf), mv > 0 ? "+%d mV" : "%d mV", static_cast<int>(mv));
                return uikit::ListItemView::stepper(tr(lang, StrId::kSettingsBatteryCal), valBuf,
                                                    gfx::icons::kBattery16);
            }
            case SettingId::kBarClock:
                return uikit::ListItemView::toggle(tr(lang, StrId::kSettingsBarClock),
                                                   cfg_ && cfg_->systemBarClockEnabled,
                                                   gfx::icons::kClock16);
            case SettingId::kBarStorage:
                return uikit::ListItemView::toggle(tr(lang, StrId::kSettingsBarStorage),
                                                   cfg_ && cfg_->systemBarSdEnabled,
                                                   gfx::icons::kHardDrive16);
            case SettingId::kBarNetwork:
                return uikit::ListItemView::toggle(tr(lang, StrId::kSettingsBarNetwork),
                                                   cfg_ && cfg_->systemBarNetworkEnabled,
                                                   gfx::icons::kWifi16);
            case SettingId::kBarBattery:
                return uikit::ListItemView::toggle(tr(lang, StrId::kSettingsBarBattery),
                                                   cfg_ && cfg_->systemBarBatteryEnabled,
                                                   gfx::icons::kBattery16);
            case SettingId::kClockFormat:
                return uikit::ListItemView::selector(
                    tr(lang, StrId::kSettingsClockFormat),
                    (cfg_ && cfg_->clock12HourEnabled) ? "12h" : "24h",
                    gfx::icons::kClock16);
            case SettingId::kClockMinimal:
                return uikit::ListItemView::toggle(tr(lang, StrId::kSettingsClockMinimal),
                                                   cfg_ && cfg_->clockMinimalEnabled,
                                                   gfx::icons::kClock16);
            case SettingId::kAutoSync:
                return uikit::ListItemView::toggle(tr(lang, StrId::kSettingsAutoSync),
                                                   cfg_ && cfg_->autoTimeSyncEnabled,
                                                   gfx::icons::kRefreshCw16);
            case SettingId::kWeatherSync:
                return uikit::ListItemView::toggle(tr(lang, StrId::kSettingsWeatherAuto),
                                                   cfg_ && cfg_->weatherSyncEnabled,
                                                   gfx::icons::kCloud16);
            case SettingId::kWeatherInterval: {
                const uint16_t mins = cfg_ ? cfg_->weatherSyncMinutes : 60u;
                std::snprintf(valBuf, sizeof(valBuf), tr(lang, StrId::kCommonMinutesFmt),
                              static_cast<unsigned>(mins));
                return uikit::ListItemView::selector(tr(lang, StrId::kSettingsWeatherInterval), valBuf,
                                                     gfx::icons::kClock16);
            }
            case SettingId::kWeatherStatus: {
                const char* st = state_ ? services::weatherSyncStateTag(state_->weatherSync.state) : "";
                INKSLIP_SNPRINTF_P(valBuf, sizeof(valBuf), INKSLIP_PSTR("%s"), st);
                return uikit::ListItemView::action(
                    tr(lang, StrId::kSettingsWeatherNow),
                    valBuf[0] ? valBuf : tr(lang, StrId::kCommonRun),
                    gfx::icons::kRefreshCw16);
            }
            case SettingId::kManualTime:
                return uikit::ListItemView::navigation(tr(lang, StrId::kSettingsManualTime), nullptr,
                                                       gfx::icons::kClock16);
            case SettingId::kTurnCustom: {
                const uint16_t sec = cfg_ ? cfg_->autoTurnIntervalSeconds : 0u;
                std::snprintf(valBuf, sizeof(valBuf), tr(lang, StrId::kCommonSecondsFmt),
                              static_cast<unsigned>(sec));
                return uikit::ListItemView::stepper(tr(lang, StrId::kSettingsTurnCustom),
                                                    sec ? valBuf : tr(lang, StrId::kCommonOff),
                                                    gfx::icons::kClock16);
            }
            case SettingId::kClockClean: {
                const uint16_t mins = cfg_ ? cfg_->clockFullCleanMinutes : 0u;
                std::snprintf(valBuf, sizeof(valBuf), tr(lang, StrId::kCommonMinutesFmt),
                              static_cast<unsigned>(mins));
                return uikit::ListItemView::stepper(tr(lang, StrId::kSettingsClockClean), valBuf,
                                                    gfx::icons::kRefreshCw16);
            }
            case SettingId::kRegion:
                return uikit::ListItemView::selector(
                    tr(lang, StrId::kSettingsRegion),
                    tr(lang, cfg_ && cfg_->timeRegion == 1 ? StrId::kSettingsShanghai :
                             (cfg_ && cfg_->timeRegion == 2) ? StrId::kSettingsBerlin : StrId::kSettingsFixed),
                    gfx::icons::kGlobe16);
            case SettingId::kStartupScreen:
                return uikit::ListItemView::selector(
                    tr(lang, StrId::kSettingsStartupScreen),
                    cfg_ && cfg_->startupScreen == 2u ? tr(lang, StrId::kSettingsStartupLast)
                    : (cfg_ && cfg_->startupScreen == 1u)
                        ? tr(lang, StrId::kSettingsStartupReader)
                        : tr(lang, StrId::kSettingsStartupLauncher),
                    gfx::icons::kBookOpen16);
            case SettingId::kAutoTurn: {
                const uint16_t sec = autoTurn_ ? autoTurn_->intervalSeconds() : 0u;
                if (sec == 0u) {
                    return uikit::ListItemView::selector(tr(lang, StrId::kSettingsAutoTurn),
                                                         tr(lang, StrId::kCommonOff),
                                                         gfx::icons::kClock16);
                }
                std::snprintf(valBuf, sizeof(valBuf), tr(lang, StrId::kCommonSecondsFmt),
                              static_cast<unsigned>(sec));
                return uikit::ListItemView::selector(tr(lang, StrId::kSettingsAutoTurn), valBuf,
                                                     gfx::icons::kClock16);
            }
            case SettingId::kClearCache:
                return uikit::ListItemView::action(tr(lang, StrId::kSettingsClearCache),
                                                   tr(lang, StrId::kCommonRun),
                                                   gfx::icons::kTrash16);
            case SettingId::kStorageClear:
                return uikit::ListItemView::action(tr(lang, StrId::kSettingsStorageClear),
                                                   tr(lang, StrId::kCommonRun),
                                                   gfx::icons::kEraser16);
            case SettingId::kResetDefaults:
                return uikit::ListItemView::action(tr(lang, StrId::kSettingsResetConfig),
                                                   tr(lang, StrId::kSettingsResetOk),
                                                   gfx::icons::kRotateCcw16);
            case SettingId::kHardwareInfo:
                return uikit::ListItemView::navigation(tr(lang, StrId::kDeviceHwTitle), nullptr,
                                                       gfx::icons::kCpu16);
            case SettingId::kSoftwareInfo:
            default:
                return uikit::ListItemView::navigation(tr(lang, StrId::kDeviceSwTitle), nullptr,
                                                       gfx::icons::kInfo16);
        }
    });
}

uikit::ListItemView SettingsScreen::infoItem(uint16_t index, char* valBuf, size_t valCap,
                                               char* auxBuf, size_t auxCap) const {
    const auto lang = activeLang(cfg_);
    using services::i18n::StrId;
    using services::i18n::tr;
    std::snprintf(valBuf, valCap, "--");
    auxBuf[0] = '\0';

    auto copyPgm = [&](const char* pgmSrc, const char* fallback) -> const char* {
        if (!pgmSrc || INKSLIP_PGM_READ_U8(pgmSrc) == 0u) return fallback;
        INKSLIP_PGM_STRNCPY(auxBuf, pgmSrc, auxCap - 1u);
        auxBuf[auxCap - 1u] = '\0';
        return auxBuf;
    };

    if (infoPage_ == 1u) {
        const auto& bi = state_ ? state_->boardInfo : runtime::BoardInfo{};
        const uint8_t hw = bi.hwFeatures;
        auto yesNo = [&](uint8_t bit) {
            return tr(lang, (hw & bit) ? StrId::kDevicePresent : StrId::kDeviceAbsent);
        };
        switch (index) {
            case 0:
                return {tr(lang, StrId::kDeviceBoard), copyPgm(bi.boardName, "--"), nullptr, false, false};
            case 1:
                return {tr(lang, StrId::kDeviceMcu), copyPgm(bi.mcuName, "--"), nullptr, false, false};
            case 2:
                std::snprintf(valBuf, valCap, tr(lang, StrId::kDeviceFmtMhz),
                              static_cast<unsigned>(bi.cpuFreqMhz));
                return {tr(lang, StrId::kDeviceCpuFreq), valBuf, nullptr, false, false};
            case 3:
                formatMbSize(valBuf, valCap, bi.flashBytes);
                return {tr(lang, StrId::kDeviceFlash), valBuf, nullptr, false, false};
            case 4:
                std::snprintf(valBuf, valCap, tr(lang, StrId::kDeviceFmtMhz),
                              static_cast<unsigned>(bi.flashSpeedHz / 1000000u));
                return {tr(lang, StrId::kDeviceFlashFreq), valBuf, nullptr, false, false};
            case 5:
                INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("%ux%u"), static_cast<unsigned>(bi.panelWidth),
                                   static_cast<unsigned>(bi.panelHeight));
                return {tr(lang, StrId::kDevicePanel), valBuf, nullptr, false, false};
            case 6:
                INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("%ux%u"), static_cast<unsigned>(bi.panelPhysWidth),
                                   static_cast<unsigned>(bi.panelPhysHeight));
                return {tr(lang, StrId::kDevicePanelPhys), valBuf, nullptr, false, false};
            case 7:
                return {tr(lang, StrId::kDevicePanelDriver),
                        copyPgm(bi.panelDriver, "--"), nullptr, false, false};
            case 8:
                return {tr(lang, StrId::kDeviceRtc),
                        cfg_ && cfg_->rtcChip == static_cast<uint8_t>(services::RtcChip::kRx8025t)
                            ? "RX8025T" : "BL8025T", nullptr, false, false};
            case 9: return {tr(lang, StrId::kDevicePeriphSd), yesNo(runtime::kHwSdSlot), nullptr, false, false};
            case 10: return {tr(lang, StrId::kDevicePeriphRtc), yesNo(runtime::kHwRtc), nullptr, false, false};
            case 11: return {tr(lang, StrId::kDevicePeriphTemp), yesNo(runtime::kHwTempHumi), nullptr, false, false};
            case 12: return {tr(lang, StrId::kDevicePeriphAdc), yesNo(runtime::kHwBatteryAdc), nullptr, false, false};
            case 13:
                return {tr(lang, StrId::kDeviceSdCard),
                        tr(lang, state_ && state_->sdMounted ? StrId::kDeviceCardPresent
                                                             : StrId::kDeviceCardAbsent),
                        nullptr, false, false};
            case 14:
                std::snprintf(valBuf, valCap, "%u", static_cast<unsigned>(partCount_));
                return {tr(lang, StrId::kDeviceSdParts), valBuf, nullptr, false, false};
            case 15:
                detail::formatTenthsMb(valBuf, valCap, lfsTotalKb_);
                return {tr(lang, StrId::kDeviceLfsTotal), valBuf, nullptr, false, false};
            case 16:
                detail::formatTenthsMb(valBuf, valCap, lfsFreeKb_);
                return {tr(lang, StrId::kDeviceLfsFree), valBuf, nullptr, false, false};
            case 17:
                if (sdTotalMb_ > 0u) formatMbSize(valBuf, valCap, static_cast<uint64_t>(sdTotalMb_) * 1024u * 1024u);
                return {tr(lang, StrId::kDeviceSdTotal), valBuf, nullptr, false, false};
            default:
                if (sdFreeMb_ > 0u) formatMbSize(valBuf, valCap, static_cast<uint64_t>(sdFreeMb_) * 1024u * 1024u);
                return {tr(lang, StrId::kDeviceSdFree), valBuf, nullptr, false, false};
        }
    }

    auto fontLabel = [&](const char* path) -> const char* {
        if (path && path[0]) return vfs::baseName(path);
        return tr(lang, StrId::kDeviceDefaultFont);
    };
    switch (index) {
        case 0:
            return {tr(lang, StrId::kDeviceFwVersion), "2.0.0-m2", nullptr, false, false};
        case 1:
            return {tr(lang, StrId::kDeviceBuildTime),
                    state_ ? copyPgm(state_->boardInfo.buildTime, "--") : "--", nullptr, false, false};
        case 2:
            std::snprintf(valBuf, valCap, "v%u", static_cast<unsigned>(api::kApiVersion));
            return {tr(lang, StrId::kDeviceApiVersion), valBuf, nullptr, false, false};
        case 3:
            std::snprintf(valBuf, valCap, "v%u", static_cast<unsigned>(services::kConfigSchemaVersion));
            return {tr(lang, StrId::kDeviceSchemaVersion), valBuf, nullptr, false, false};
        case 4:
            return {tr(lang, StrId::kDeviceResetReason),
                    resetReasonLabel(lang, resetReason_), nullptr, false, false};
        case 5: {
            const uint32_t secs = uptimeSecs_;
            if (secs >= 3600u) {
                std::snprintf(valBuf, valCap, tr(lang, StrId::kDeviceFmtDurHms),
                              static_cast<unsigned>(secs / 3600u),
                              static_cast<unsigned>((secs / 60u) % 60u));
            } else {
                std::snprintf(valBuf, valCap, tr(lang, StrId::kDeviceFmtDurMs),
                              static_cast<unsigned>(secs / 60u),
                              static_cast<unsigned>(secs % 60u));
            }
            return {tr(lang, StrId::kDeviceUptime), valBuf, nullptr, false, false};
        }
        case 6:
            if (heapValid_) INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("%lu KB"), static_cast<unsigned long>(freeHeapKb_));
            return {tr(lang, StrId::kDeviceFreeHeap), valBuf, nullptr, false, false};
        case 7:
            if (heapValid_) INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("%lu KB"), static_cast<unsigned long>(maxBlockKb_));
            return {tr(lang, StrId::kDeviceMaxBlock), valBuf, nullptr, false, false};
        case 8:
            if (heapValid_) INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("%lu KB"), static_cast<unsigned long>(minHeapKb_));
            return {tr(lang, StrId::kDeviceMinHeap), valBuf, nullptr, false, false};
        case 9:
            if (stackValid_) INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("%lu KB"), static_cast<unsigned long>(stackKb_));
            return {tr(lang, StrId::kDeviceStackFree), valBuf, nullptr, false, false};
        case 10:
            std::snprintf(valBuf, valCap, "%lu", static_cast<unsigned long>(partialRefreshes_));
            return {tr(lang, StrId::kDevicePartialRef), valBuf, nullptr, false, false};
        case 11:
            std::snprintf(valBuf, valCap, "%lu", static_cast<unsigned long>(fullRefreshes_));
            return {tr(lang, StrId::kDeviceFullRef), valBuf, nullptr, false, false};
        case 12:
            std::snprintf(valBuf, valCap, "%lu", static_cast<unsigned long>(panelFailures_));
            return {tr(lang, StrId::kDevicePanelFail), valBuf, nullptr, false, false};
        case 13:
            std::snprintf(valBuf, valCap, "%lu", static_cast<unsigned long>(cmdOverflows_));
            return {tr(lang, StrId::kDeviceCmdOverflow), valBuf, nullptr, false, false};
        case 14:
            return {tr(lang, StrId::kDeviceFontReading),
                    fontLabel(cfg_ ? cfg_->readingFontPath : nullptr), nullptr, false, false};
        case 15:
            return {tr(lang, StrId::kDeviceFontUi),
                    fontLabel(cfg_ ? cfg_->uiFontPath : nullptr), nullptr, false, false};
        default:
            return {tr(lang, StrId::kDeviceLang), services::i18n::localeNativeName(lang), nullptr, false, false};
    }
}

}  // namespace apps
