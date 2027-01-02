#include "utility_screens.h"
#include "utility_screens_internal.h"

#include <cstddef>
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
    SettingsScreen::SettingId::kFlipDisplay,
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
    SettingsScreen::SettingId::kDiagnostics,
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
    INKSLIP_SNPRINTF_P(out, cap, INKSLIP_PSTR("%lu MB"), static_cast<unsigned long>(mb));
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
using FontCandidateVisitor = void (*)(void* user, uint8_t idx, const char* fullPath);

#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
void visitExternalFontCandidates(const vfs::MountTable& vfs, const core::ISdStorage* sdStorage,
                                 const char* activePath, FontCandidateVisitor visit, void* user) {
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
            visit(user, idx, fullPath);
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
            if (INKSLIP_SNPRINTF_P(sdFonts, sizeof(sdFonts), INKSLIP_PSTR("%s/fonts"), info.path) > 0) scanDir(sdFonts);
        }
    }
    if (!activeSeen && idx < uikit::OptionPicker::kMaxOptions) {
        visit(user, idx, activePath);
    }
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
void pushSaveConfig(runtime::ScreenContext& ctx, services::i18n::Lang lang) {
    if (!ctx.commands.push(core::Command::simple(core::CommandType::kSaveConfig))) {
        ctx.compositor.showToast(services::i18n::tr(lang, services::i18n::StrId::kErrorSaveFailed),
                                 ctx.state.nowMs);
    }
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
void openPickerDlg(runtime::ScreenContext& ctx, services::i18n::Lang lang, uint16_t id,
                   services::i18n::StrId title, const char* const* opts, uint8_t count,
                   uint8_t active) {
    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::OptionPicker>(
        id, services::i18n::tr(lang, title), opts, count, active < count ? active : 0u));
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
void openStepperDlg(runtime::ScreenContext& ctx, services::i18n::Lang lang, uint16_t id,
                    services::i18n::StrId title, int16_t value, int16_t lo, int16_t hi,
                    int16_t step = 1, const char* unit = "",
                    uikit::StepperFormat fmt = uikit::StepperFormat::kInteger) {
    ctx.compositor.setOverlay(ctx.overlaySlot.emplace<uikit::StepperDialog>(
        id, services::i18n::tr(lang, title), value, lo, hi, step, unit, fmt));
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
void commitU8Enum(runtime::ScreenContext& ctx, services::i18n::Lang lang, uint8_t& field,
                  int16_t v, int16_t maxExclusive) {
    if (v >= 0 && v < maxExclusive && static_cast<uint8_t>(v) != field) {
        field = static_cast<uint8_t>(v);
        pushSaveConfig(ctx, lang);
    }
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
void toggleBoolSetting(runtime::ScreenContext& ctx, services::i18n::Lang lang,
                       const uikit::ListView& list, bool& field) {
    field = !field;
    pushSaveConfig(ctx, lang);
    ctx.compositor.invalidate(list.rowRect(list.selected()));
}

struct BoolSettingDef {
    SettingsScreen::SettingId id;
    uint16_t cfgOffset;
    services::i18n::StrId label;
    const uint8_t* icon16;
};

constexpr BoolSettingDef kBoolSettings[] INKSLIP_PROGMEM = {
    {SettingsScreen::SettingId::kSystemBar, offsetof(services::Config, readerStatusBarEnabled),
     services::i18n::StrId::kSettingsSystemBar, gfx::icons::kList16},
    {SettingsScreen::SettingId::kKinsoku, offsetof(services::Config, kinsokuEnabled),
     services::i18n::StrId::kSettingsKinsoku, gfx::icons::kType16},
    {SettingsScreen::SettingId::kInvertDisplay, offsetof(services::Config, invertDisplayEnabled),
     services::i18n::StrId::kSettingsInvertDisplay, gfx::icons::kMoon16},
    {SettingsScreen::SettingId::kFlipDisplay, offsetof(services::Config, displayFlippedEnabled),
     services::i18n::StrId::kSettingsFlipDisplay, gfx::icons::kRotateCcw16},
    {SettingsScreen::SettingId::kLowPowerIdle, offsetof(services::Config, lowPowerIdleEnabled),
     services::i18n::StrId::kSettingsLowPowerIdle, gfx::icons::kPower16},
    {SettingsScreen::SettingId::kSdEnabled, offsetof(services::Config, sdEnabled),
     services::i18n::StrId::kSettingsSdEnabled, gfx::icons::kHardDrive16},
    {SettingsScreen::SettingId::kWifiAutoConnect, offsetof(services::Config, wifiAutoConnectEnabled),
     services::i18n::StrId::kSettingsWifiAutoConnect, gfx::icons::kRefreshCw16},
    {SettingsScreen::SettingId::kShowSystemFiles, offsetof(services::Config, showSystemFilesEnabled),
     services::i18n::StrId::kSettingsShowSystemFiles, gfx::icons::kFolder16},
    {SettingsScreen::SettingId::kBarClock, offsetof(services::Config, systemBarClockEnabled),
     services::i18n::StrId::kSettingsBarClock, gfx::icons::kClock16},
    {SettingsScreen::SettingId::kBarStorage, offsetof(services::Config, systemBarSdEnabled),
     services::i18n::StrId::kSettingsBarStorage, gfx::icons::kHardDrive16},
    {SettingsScreen::SettingId::kBarNetwork, offsetof(services::Config, systemBarNetworkEnabled),
     services::i18n::StrId::kSettingsBarNetwork, gfx::icons::kWifi16},
    {SettingsScreen::SettingId::kBarBattery, offsetof(services::Config, systemBarBatteryEnabled),
     services::i18n::StrId::kSettingsBarBattery, gfx::icons::kBattery16},
    {SettingsScreen::SettingId::kClockMinimal, offsetof(services::Config, clockMinimalEnabled),
     services::i18n::StrId::kSettingsClockMinimal, gfx::icons::kClock16},
    {SettingsScreen::SettingId::kAutoSync, offsetof(services::Config, autoTimeSyncEnabled),
     services::i18n::StrId::kSettingsAutoSync, gfx::icons::kRefreshCw16},
    {SettingsScreen::SettingId::kWeatherSync, offsetof(services::Config, weatherSyncEnabled),
     services::i18n::StrId::kSettingsWeatherAuto, gfx::icons::kCloud16},
};

bool findBoolSetting(SettingsScreen::SettingId id, BoolSettingDef& out) {
    for (size_t i = 0u; i < sizeof(kBoolSettings) / sizeof(kBoolSettings[0]); ++i) {
        INKSLIP_PGM_MEMCPY(&out, &kBoolSettings[i], sizeof(out));
        if (out.id == id) return true;
    }
    return false;
}
}  // namespace

const char* SettingsScreen::barTitle() const {
    const auto lang = activeLang(cfg_);
    if (infoPage_ == 1u) return services::i18n::tr(lang, services::i18n::StrId::kDeviceHwTitle);
    if (infoPage_ == 2u) return services::i18n::tr(lang, services::i18n::StrId::kDeviceSwTitle);
    if (infoPage_ == 3u) return services::i18n::tr(lang, services::i18n::StrId::kDeviceDiagTitle);
    if (activeGroup() >= 0 && activeGroup() < static_cast<int8_t>(kGroupCount)) {
        return services::i18n::tr(lang, readSettingsGroup(static_cast<uint8_t>(activeGroup())).titleId);
    }
    return services::i18n::tr(lang, services::i18n::StrId::kSettingsTitle);
}

uint16_t SettingsScreen::activeItemCount() const {
    if (infoPage_ == 1u) return 19u;
    if (infoPage_ == 2u) return 17u;
    if (infoPage_ == 3u) return 19u;
    if (infoPage_ != 0u) return 0u;
    if (activeGroup() >= 0 && activeGroup() < static_cast<int8_t>(kGroupCount)) {
        return readSettingsGroup(static_cast<uint8_t>(activeGroup())).count;
    }
    return kGroupCount;
}

SettingsScreen::SettingId SettingsScreen::settingAt(uint16_t index) const {
    if (infoPage_ != 0u || activeGroup() < 0 || activeGroup() >= static_cast<int8_t>(kGroupCount)) {
        return SettingId::kLanguage;
    }
    const auto grp = readSettingsGroup(static_cast<uint8_t>(activeGroup()));
    return readSettingsGroupItem(grp, index);
}

void SettingsScreen::onEnter(runtime::ScreenContext& ctx) {
    cfg_ = &ctx.config;
    autoTurn_ = &ctx.autoTurn;
    state_ = &ctx.state;
    sdStorage_ = ctx.sdStorage;
    setActiveGroup(-1);
    infoPage_ = 0u;
    savedGroupFocus_ = 0u;
    syncList(ctx.compositor.viewport());
    list_.setSelected(0u);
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
    if (infoPage_ != 0u) refreshInfoStats(ctx);
}

void SettingsScreen::refreshInfoStats(runtime::ScreenContext& ctx) {
    uptimeSecs_ = ctx.state.nowMs / 1000u;
    services::DiagnosticsSnapshot snap{};
    if (ctx.updateDiagnostics(snap, infoPage_ == 3u)) {
        resetReason_ = static_cast<uint8_t>(snap.resetReason);
        freeHeapKb_ = static_cast<uint16_t>(snap.memory.freeHeapBytes / 1024u);
        maxBlockKb_ = static_cast<uint16_t>(snap.memory.largestFreeBlockBytes / 1024u);
        minHeapKb_ = static_cast<uint16_t>(snap.memory.minFreeHeapBytes / 1024u);
        stackKb_ = static_cast<uint16_t>(snap.memory.stackHeadroomBytes / 1024u);
        heapValid_ = snap.memory.heapValid;
        stackValid_ = snap.memory.stackValid;
        partialRefreshes_ = snap.partialRefreshes;
        fullRefreshes_ = snap.fullRefreshes;
        panelFailures_ = snap.panelFailures;
        cmdOverflows_ = snap.commandQueueOverflows;
        sdMountKhz_ = static_cast<uint16_t>(snap.sdMountHz / 1000u);
        panelTimeouts_ = snap.panelTimeouts;
        batMv_ = snap.probeBatMv;
        staleDropped_ = static_cast<uint16_t>(snap.staleEventsDropped > 65535u ? 65535u : snap.staleEventsDropped);
        tempTenths_ = snap.probeTempTenths;
        humiPct_ = snap.probeHumiPct;
        rtcStatus_ = snap.rtcStatus;
        rtcI2cErr_ = snap.rtcI2cErr;
        rtcMarker_ = snap.rtcMarker;
        rtcFlags_ = snap.rtcFlags;
        rtcControl_ = snap.rtcControl;
        rightKeyPin_ = snap.rightKeyPin;
        keyDownMask_ = snap.keyDownMask;
        diagFlags_ = snap.diagFlags;
    }

    if (infoPage_ != 1u && infoPage_ != 3u) return;
    partCount_ = 0u;
    uint64_t sdTotalBytes = 0u;
    uint64_t sdFreeBytes = 0u;
    if (sdStorage_) {
        sdStorage_->refresh();
        if (sdStorage_->tableState() == core::SdTableState::kReady) sdStorage_->refreshStorageStats();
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
    const uint32_t lfsTotal = lfs.mounted ? static_cast<uint32_t>(lfs.totalBytes / 1024u) : 0u;
    const uint32_t lfsFree = (lfs.mounted && lfs.totalBytes >= lfs.usedBytes)
                                 ? static_cast<uint32_t>((lfs.totalBytes - lfs.usedBytes) / 1024u) : 0u;
    lfsTotalKb_ = static_cast<uint16_t>(lfsTotal > 65535u ? 65535u : lfsTotal);
    lfsFreeKb_ = static_cast<uint16_t>(lfsFree > 65535u ? 65535u : lfsFree);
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
    const bool detail = activeGroup() >= 0 || infoPage_ != 0u;
    const int16_t split = detail ? (viewport.w >= 360 ? 112 : 80) : 0;
    // Keep all six groups visible. A wrap then changes only the focus strip.
    const int16_t rowH = detail ? uikit::ListView::defaultRowHeightFor(viewport)
                                : static_cast<int16_t>((viewport.h - top) / kGroupCount);
    list_.configure({static_cast<int16_t>(viewport.x + split), static_cast<int16_t>(viewport.y + top),
                     static_cast<int16_t>(viewport.w - split), static_cast<int16_t>(viewport.h - top)},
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
            setActiveGroup(static_cast<int8_t>(savedGroupFocus_ < kGroupCount ? savedGroupFocus_ : 4u));
            syncList(ctx.compositor.viewport());
            uint16_t target = 0u;
            for (uint16_t i = 0u; i < activeItemCount(); ++i) {
                const SettingId id = settingAt(i);
                if ((closedPage == 1u && id == SettingId::kHardwareInfo) ||
                    (closedPage == 2u && id == SettingId::kSoftwareInfo) ||
                    (closedPage == 3u && id == SettingId::kDiagnostics)) {
                    target = i;
                    break;
                }
            }
            list_.setSelected(target);
            ctx.compositor.invalidateFull(false);
        }
        return;
    }

    auto save = [&]() { pushSaveConfig(ctx, lang); };
    auto stepper = [&](uint16_t id, StrId label, int16_t value, int16_t lo, int16_t hi,
                       int16_t step = 1, const char* unit = "") {
        openStepperDlg(ctx, lang, id, label, value, lo, hi, step, unit);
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
            case kDlgLayout: commitU8Enum(ctx, lang, ctx.config.readingLayout, v, 4); break;
            case kDlgOrientation: commitU8Enum(ctx, lang, ctx.config.readingOrientation, v, 2); break;
            case kDlgStartupScreen: commitU8Enum(ctx, lang, ctx.config.startupScreen, v, 6); break;
            case kDlgRegion: commitU8Enum(ctx, lang, ctx.config.timeRegion, v, 3); break;
            case kDlgRtcChip: commitU8Enum(ctx, lang, ctx.config.rtcChip, v, 2); break;
            case kDlgStandby: commitU8Enum(ctx, lang, ctx.config.standbyMode, v, 4); break;
            case kDlgQuickHold: commitU8Enum(ctx, lang, ctx.config.quickHoldAction, v, 3); break;
            case kDlgRightKeyPin: commitU8Enum(ctx, lang, ctx.config.rightKeyPin, v, 3); break;
            case kDlgSdMaxFreq: commitU8Enum(ctx, lang, ctx.config.sdMaxFrequency, v, 3); break;
            case kDlgFileManagerMode: commitU8Enum(ctx, lang, ctx.config.fileManagerMode, v, 2); break;
            case kDlgBatteryDisplay: commitU8Enum(ctx, lang, ctx.config.batteryDisplay, v, 4); break;
            case kDlgClockFormat:
                if (v >= 0 && v <= 1 && (v == 1) != ctx.config.clock12HourEnabled) {
                    ctx.config.clock12HourEnabled = (v == 1);
                    save();
                }
                break;
            case kDlgFontSize:
                if (v >= 0 && static_cast<size_t>(v) < services::kReaderFontSizeCount) {
                    ctx.config.readingFontSizePx = services::kReaderFontSizes[v];
                    save();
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
                    struct PickCtx {
                        int16_t target;
                        char* out;
                        size_t cap;
                    } pctx{v, targetPath, targetCap};
                    char picked[sizeof(ctx.config.readingFontPath)]{};
                    pctx.out = picked;
                    visitExternalFontCandidates(ctx.vfs, ctx.sdStorage, targetPath,
                        [](void* u, uint8_t idx, const char* path) {
                            auto* pc = static_cast<PickCtx*>(u);
                            if (static_cast<int16_t>(idx) == pc->target) {
                                INKSLIP_SNPRINTF_P(pc->out, pc->cap, INKSLIP_PSTR("%s"), path);
                            }
                        }, &pctx);
                    if (picked[0] != '\0' && std::strcmp(targetPath, picked) != 0) {
                        INKSLIP_SNPRINTF_P(targetPath, targetCap, INKSLIP_PSTR("%s"), picked);
                        save();
                    }
                }
                break;
            }
            case kDlgFullCleanEvery:
                if (v >= 1 && v <= 100) {
                    ctx.config.fullCleanIntervalPages = static_cast<uint16_t>(v);
                    save();
                }
                break;
            case kDlgAutoSleep:
                ctx.config.autoSleepMinutes = static_cast<uint16_t>(v >= 0 ? v : 0);
                save();
                break;
            case kDlgTimeZone:
                if (v >= -720 && v <= 840) {
                    ctx.config.utcOffsetMinutes = v;
                    save();
                }
                break;
            case kDlgBatteryCal:
                if (v >= -500 && v <= 500) {
                    ctx.config.batteryCalibrationMv = v;
                    save();
                }
                break;
            case kDlgClockClean:
                if (v >= 1 && v <= 120 && v != ctx.config.clockFullCleanMinutes) {
                    ctx.config.clockFullCleanMinutes = static_cast<uint8_t>(v);
                    save();
                }
                break;
            case kDlgWeatherInterval: {
                static const uint16_t kIntervals[4] INKSLIP_PROGMEM = {30u, 60u, 180u, 360u};
                const uint16_t chosen = v >= 0 && v < 4 ? INKSLIP_PGM_READ_U16(&kIntervals[v]) : 0u;
                if (chosen != 0u && chosen != ctx.config.weatherSyncMinutes) {
                    ctx.config.weatherSyncMinutes = chosen;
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
            if (activeGroup() < 0) {
                savedGroupFocus_ = list_.selected();
                setActiveGroup(static_cast<int8_t>(savedGroupFocus_ < kGroupCount ? savedGroupFocus_ : 0u));
                syncList(ctx.compositor.viewport());
                list_.setSelected(0u);
                ctx.compositor.invalidateFull(false);
                break;
            }
            {
                const SettingId sid = settingAt(list_.selected());
                BoolSettingDef boolDef{};
                if (findBoolSetting(sid, boolDef)) {
                    toggleBoolSetting(ctx, lang, list_,
                                      *reinterpret_cast<bool*>(
                                          reinterpret_cast<uint8_t*>(&ctx.config) + boolDef.cfgOffset));
                    break;
                }
            }
            switch (settingAt(list_.selected())) {
                case SettingId::kLanguage: {
                    const uint8_t count = static_cast<uint8_t>(services::i18n::Lang::kCount);
                    const char* langs[4]{};
                    for (uint8_t i = 0; i < count && i < 4u; ++i) {
                        langs[i] = services::i18n::localeNativeName(static_cast<services::i18n::Lang>(i));
                    }
                    openPickerDlg(ctx, lang, kDlgLanguage, StrId::kSettingsLanguage, langs, count,
                                  ctx.config.locale);
                    break;
                }
                case SettingId::kFontSize: {
                    char sizeBuf[services::kReaderFontSizeCount][6];
                    const char* sizes[services::kReaderFontSizeCount];
                    uint8_t cur = 0;
                    for (uint8_t i = 0; i < services::kReaderFontSizeCount; ++i) {
                        INKSLIP_SNPRINTF_P(sizeBuf[i], sizeof(sizeBuf[i]), INKSLIP_PSTR("%upx"),
                                           static_cast<unsigned>(services::kReaderFontSizes[i]));
                        sizes[i] = sizeBuf[i];
                        if (services::kReaderFontSizes[i] == ctx.config.readingFontSizePx) cur = i;
                    }
                    openPickerDlg(ctx, lang, kDlgFontSize, StrId::kSettingsFontSize, sizes,
                                  services::kReaderFontSizeCount, cur);
                    break;
                }
                case SettingId::kExternalFont:
                case SettingId::kUiFont: {
                    if (ctx.sdStorage) ctx.sdStorage->refresh();
                    const bool isReading = (settingAt(list_.selected()) == SettingId::kExternalFont);
                    const char* activePath = isReading ? ctx.config.readingFontPath : ctx.config.uiFontPath;
                    char optBuf[uikit::OptionPicker::kMaxOptions][20]{};
                    const char* opts[uikit::OptionPicker::kMaxOptions]{};
                    gfx::copyUtf8Truncated(optBuf[0], sizeof(optBuf[0]),
                                           tr(lang, StrId::kSettingsFontDefault));
                    opts[0] = optBuf[0];
                    struct ListCtx {
                        char (*buf)[20];
                        const char** opts;
                        const char* activePath;
                        uint8_t count;
                        uint8_t cur;
                    } lctx{optBuf, opts, activePath, 1u, 0u};
                    visitExternalFontCandidates(ctx.vfs, ctx.sdStorage, activePath,
                        [](void* u, uint8_t idx, const char* path) {
                            auto* lc = static_cast<ListCtx*>(u);
                            if (idx < uikit::OptionPicker::kMaxOptions) {
                                gfx::copyUtf8Truncated(lc->buf[idx], 20u, vfs::baseName(path));
                                lc->opts[idx] = lc->buf[idx];
                                if (lc->activePath[0] != '\0' && std::strcmp(lc->activePath, path) == 0) {
                                    lc->cur = idx;
                                }
                                if (idx + 1u > lc->count) lc->count = static_cast<uint8_t>(idx + 1u);
                            }
                        }, &lctx);
                    openPickerDlg(ctx, lang, isReading ? kDlgExternalFont : kDlgUiFont,
                                  isReading ? StrId::kSettingsFont : StrId::kSettingsUiFont,
                                  opts, lctx.count, lctx.cur);
                    break;
                }
                case SettingId::kLayout: {
                    const char* labels[4];
                    for (uint8_t i = 0; i < 4u; ++i) labels[i] = settingsLayoutLabel(i, lang);
                    openPickerDlg(ctx, lang, kDlgLayout, StrId::kSettingsLayout, labels, 4u,
                                  ctx.config.readingLayout);
                    break;
                }
                case SettingId::kOrientation: {
                    const char* labels[2] = {
                        tr(lang, StrId::kSettingsOrientLand),
                        tr(lang, StrId::kSettingsOrientPort),
                    };
                    openPickerDlg(ctx, lang, kDlgOrientation, StrId::kSettingsOrientation, labels, 2u,
                                  ctx.config.readingOrientation);
                    break;
                }
                case SettingId::kWordWrap:
                    toggleBoolSetting(ctx, lang, list_, ctx.config.asciiWordWrapEnabled);
                    break;
                case SettingId::kFullCleanEvery:
                    openStepperDlg(ctx, lang, kDlgFullCleanEvery, StrId::kSettingsFullClean,
                                   static_cast<int16_t>(ctx.config.fullCleanIntervalPages), 1, 100, 5, "p");
                    break;
                case SettingId::kBatteryDisplay: {
                    const char* labels[4];
                    for (uint8_t i = 0; i < 4; ++i) labels[i] = batteryDisplayLabel(i, lang);
                    openPickerDlg(ctx, lang, kDlgBatteryDisplay, StrId::kSettingsBatteryDisplay,
                                  labels, 4u, ctx.config.batteryDisplay);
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
                    openPickerDlg(ctx, lang, kDlgStandby, StrId::kSettingsStandbyMode, modes, 4u,
                                  ctx.config.standbyMode);
                    break;
                }
                case SettingId::kAutoSleep:
                    openStepperDlg(ctx, lang, kDlgAutoSleep, StrId::kSettingsAutoSleep,
                                   static_cast<int16_t>(ctx.config.autoSleepMinutes), 0, 120, 5, "min");
                    break;
                case SettingId::kTimeZone:
                    openStepperDlg(ctx, lang, kDlgTimeZone, StrId::kSettingsTimeZone,
                                   ctx.config.utcOffsetMinutes, -720, 840, 30, "",
                                   uikit::StepperFormat::kUtcOffset);
                    break;
                case SettingId::kQuickHold: {
                    const char* actions[] = {
                        tr(lang, StrId::kSettingsQuickSleep),
                        tr(lang, StrId::kSettingsQuickTransfer),
                        tr(lang, StrId::kSettingsQuickClean),
                    };
                    openPickerDlg(ctx, lang, kDlgQuickHold, StrId::kSettingsQuickHold, actions, 3u,
                                  ctx.config.quickHoldAction);
                    break;
                }
                case SettingId::kRightKeyPin: {
                    const char* pins[] = {tr(lang, StrId::kCommonAuto), "GPIO3", "GPIO5"};
                    openPickerDlg(ctx, lang, kDlgRightKeyPin, StrId::kSettingsRightKeyPin, pins, 3u,
                                  ctx.config.rightKeyPin);
                    break;
                }
                case SettingId::kRtcChip: {
                    const char* chips[2] = {"BL8025T", "RX8025T"};
                    openPickerDlg(ctx, lang, kDlgRtcChip, StrId::kSettingsRtcChip, chips, 2u,
                                  ctx.config.rtcChip);
                    break;
                }
                case SettingId::kSdMaxFreq: {
                    const char* freqs[] = {
                        tr(lang, StrId::kSettingsSdFreq4MHz),
                        tr(lang, StrId::kSettingsSdFreq1MHz),
                        tr(lang, StrId::kSettingsSdFreq400kHz),
                    };
                    openPickerDlg(ctx, lang, kDlgSdMaxFreq, StrId::kSettingsSdMaxFreq, freqs, 3u,
                                  ctx.config.sdMaxFrequency);
                    break;
                }
                case SettingId::kWifiNetwork:
                    openWifiPicker(ctx, kDlgWifiNetwork);
                    break;
                case SettingId::kWifiStatus: {
                    char msg[64]{};
                    if (ctx.state.wifiConnected) {
                        if (ctx.state.wifiIp[0]) {
                            INKSLIP_SNPRINTF_P(msg, sizeof(msg), INKSLIP_PSTR("%s %s (%ddBm)"),
                                          ctx.config.wifiSsid[0] ? ctx.config.wifiSsid
                                                                 : tr(lang, StrId::kSettingsWifiConnected),
                                          ctx.state.wifiIp, static_cast<int>(ctx.state.wifiRssi));
                        } else {
                            INKSLIP_SNPRINTF_P(msg, sizeof(msg), INKSLIP_PSTR("%s"),
                                          ctx.config.wifiSsid[0] ? ctx.config.wifiSsid
                                                                 : tr(lang, StrId::kSettingsWifiConnected));
                        }
                    } else if (ctx.state.wifiConnecting) {
                        INKSLIP_SNPRINTF_P(msg, sizeof(msg), INKSLIP_PSTR("%s"), tr(lang, StrId::kSettingsWifiConnecting));
                    } else {
                        INKSLIP_SNPRINTF_P(msg, sizeof(msg), INKSLIP_PSTR("%s"), tr(lang, StrId::kSettingsWifiNotConnected));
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
                    openPickerDlg(ctx, lang, kDlgFileManagerMode, StrId::kSettingsFileManagerMode, modes, 2u,
                                  ctx.config.fileManagerMode < 2u
                                      ? ctx.config.fileManagerMode
                                      : static_cast<uint8_t>(services::FileManagerMode::kSimple));
                    break;
                }
                case SettingId::kBatteryCal:
                    openStepperDlg(ctx, lang, kDlgBatteryCal, StrId::kSettingsBatteryCal,
                                   ctx.config.batteryCalibrationMv, -500, 500, 10, "mV",
                                   uikit::StepperFormat::kSigned);
                    break;
                case SettingId::kClockFormat: {
                    const char* formats[2] = {"24h", "12h"};
                    openPickerDlg(ctx, lang, kDlgClockFormat, StrId::kSettingsClockFormat, formats, 2u,
                                  ctx.config.clock12HourEnabled ? 1u : 0u);
                    break;
                }
                case SettingId::kWeatherInterval: {
                    static const uint16_t kMins[4] INKSLIP_PROGMEM = {30u, 60u, 180u, 360u};
                    char optBuf[4][6];
                    const char* opts[4];
                    for (uint8_t i = 0; i < 4u; ++i) {
                        INKSLIP_SNPRINTF_P(optBuf[i], sizeof(optBuf[i]), INKSLIP_PSTR("%um"),
                                           static_cast<unsigned>(INKSLIP_PGM_READ_U16(&kMins[i])));
                        opts[i] = optBuf[i];
                    }
                    uint8_t cur = ctx.config.weatherSyncMinutes <= 30u ? 0u
                                  : (ctx.config.weatherSyncMinutes <= 60u ? 1u
                                     : (ctx.config.weatherSyncMinutes <= 180u ? 2u : 3u));
                    openPickerDlg(ctx, lang, kDlgWeatherInterval, StrId::kWeatherTitle, opts, 4u, cur);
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
                    openPickerDlg(ctx, lang, kDlgRegion, StrId::kSettingsRegion, regions, 3u,
                                  ctx.config.timeRegion < 3u ? ctx.config.timeRegion : 0u);
                    break;
                }
                case SettingId::kStartupScreen: {
                    const char* modes[6] = {
                        tr(lang, StrId::kSettingsStartupLauncher),
                        tr(lang, StrId::kSettingsStartupReader),
                        tr(lang, StrId::kSettingsStartupLast),
                        tr(lang, StrId::kClockTitle),
                        tr(lang, StrId::kWeatherTitle),
                        tr(lang, StrId::kFilesTitle),
                    };
                    openPickerDlg(ctx, lang, kDlgStartupScreen, StrId::kSettingsStartupScreen, modes, 6u,
                                  ctx.config.startupScreen < 6u ? ctx.config.startupScreen : 0u);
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
                            INKSLIP_SNPRINTF_P(optBuf[i], sizeof(optBuf[i]), INKSLIP_PSTR("%s"), tr(lang, StrId::kCommonOff));
                        } else {
                            std::snprintf(optBuf[i], sizeof(optBuf[i]), tr(lang, StrId::kCommonSecondsFmt),
                                          static_cast<unsigned>(sec));
                        }
                        opts[i] = optBuf[i];
                        if (sec == curSec) cur = static_cast<uint8_t>(i);
                    }
                    openPickerDlg(ctx, lang, kDlgAutoTurn, StrId::kSettingsAutoTurn, opts,
                                  static_cast<uint8_t>(services::AutoTurnController::kPresetCount), cur);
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
                case SettingId::kDiagnostics:
                    enterInfoPage(3u, ctx);
                    break;
                default:
                    break;
            }
            break;
        case core::Action::kBack:
            if (activeGroup() >= 0) {
                setActiveGroup(-1);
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
    const auto area = list_.area();
    if (area.x > viewport.x && damage.x < area.x) {
        // The group does not change while the list scrolls, including on the info pages.
        const int16_t width = area.x - viewport.x - 2;
        const int16_t mid = area.y + area.h / 2;
        const uint8_t* icon = infoPage_ == 1u ? gfx::icons::kCpu16 :
                              infoPage_ == 2u ? gfx::icons::kInfo16 :
                              infoPage_ == 3u ? gfx::icons::kGauge16 :
                              readSettingsGroup(static_cast<uint8_t>(activeGroup())).icon16;
        canvas.drawVLine(area.x - 2, area.y + 5, area.h - 10, true);
        canvas.drawBitmap1BppProgmem(viewport.x + width / 2 - 8, mid - 30, icon, 16, 16, true);
        const uint8_t prev = font.pixelSize();
        font.setTargetPixelSize(12);
        // SystemBar already names the open group. Keep its parent in the left column.
        font.drawTextCentered(canvas, viewport.x, mid - 6, width, tr(lang, StrId::kSettingsTitle), true);
        if (!infoPage_) {
            char count[12];
            INKSLIP_SNPRINTF_P(count, sizeof(count), INKSLIP_PSTR("%02u / %02u"),
                               static_cast<unsigned>(activeGroup() + 1), static_cast<unsigned>(kGroupCount));
            font.drawTextCentered(canvas, viewport.x, mid + 16, width, count, true);
        }
        font.setTargetPixelSize(prev);
    }
    if (infoPage_ != 0u) {
        // Buffers must outlive the lambda call: ListView::drawRow dereferences the returned pointers
        // after the fetch callback has returned.
        char valBuf[40] = {};
        char auxBuf[32] = {};
        list_.render(canvas, font, damage, [&](uint16_t idx) -> uikit::ListItemView {
            return infoItem(idx, valBuf, sizeof(valBuf), auxBuf, sizeof(auxBuf));
        }, false);
        return;
    }

    char valBuf[36] = {};

    if (activeGroup() < 0) {
        list_.render(canvas, font, damage, [&](uint16_t idx) -> uikit::ListItemView {
            const auto grp = readSettingsGroup(static_cast<uint8_t>(idx < kGroupCount ? idx : 0u));
            valBuf[0] = '\0';
            switch (idx) {
                case 0:
                    INKSLIP_SNPRINTF_P(valBuf, sizeof(valBuf), INKSLIP_PSTR("%upx / %s"),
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
                        INKSLIP_SNPRINTF_P(valBuf, sizeof(valBuf), INKSLIP_PSTR("%s"),
                                      tr(lang, shanghai ? StrId::kSettingsShanghai : StrId::kSettingsBerlin));
                    } else {
                        formatUtcZone(valBuf, sizeof(valBuf), cfg_ ? cfg_->utcOffsetMinutes : 0);
                    }
                    break;
                case 3: {
                    const uint16_t mins = cfg_ ? cfg_->autoSleepMinutes : 10u;
                    if (mins == 0u) {
                        INKSLIP_SNPRINTF_P(valBuf, sizeof(valBuf), INKSLIP_PSTR("%s"), tr(lang, StrId::kCommonOff));
                    } else {
                        std::snprintf(valBuf, sizeof(valBuf), tr(lang, StrId::kCommonMinutesFmt),
                                      static_cast<unsigned>(mins));
                    }
                    break;
                }
                case 4:
                    INKSLIP_SNPRINTF_P(valBuf, sizeof(valBuf), INKSLIP_PSTR("%s"), services::i18n::localeNativeName(lang));
                    break;
                case 5:
                default:
                    if (state_ && state_->wifiConnected) {
                        INKSLIP_SNPRINTF_P(valBuf, sizeof(valBuf), INKSLIP_PSTR("%s"),
                                      cfg_ && cfg_->wifiSsid[0] ? cfg_->wifiSsid
                                                                : tr(lang, StrId::kSettingsWifiConnected));
                    } else if (state_ && state_->wifiConnecting) {
                        INKSLIP_SNPRINTF_P(valBuf, sizeof(valBuf), INKSLIP_PSTR("%s"), tr(lang, StrId::kSettingsWifiConnecting));
                    } else {
                        INKSLIP_SNPRINTF_P(valBuf, sizeof(valBuf), INKSLIP_PSTR("%s"), tr(lang, StrId::kSettingsWifiNotConnected));
                    }
                    break;
            }
            return uikit::ListItemView::navigation(tr(lang, grp.titleId), valBuf, grp.icon16);
        });
        return;
    }

    list_.render(canvas, font, damage, [&](uint16_t idx) -> uikit::ListItemView {
        valBuf[0] = '\0';
        const SettingId sid = settingAt(idx);
        BoolSettingDef boolDef{};
        if (findBoolSetting(sid, boolDef)) {
            const bool on = cfg_ && *reinterpret_cast<const bool*>(
                                        reinterpret_cast<const uint8_t*>(cfg_) + boolDef.cfgOffset);
            return uikit::ListItemView::toggle(tr(lang, boolDef.label), on, boolDef.icon16);
        }
        switch (sid) {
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
                        INKSLIP_SNPRINTF_P(valBuf, sizeof(valBuf), INKSLIP_PSTR("%s"), state_->wifiIp);
                    } else {
                        INKSLIP_SNPRINTF_P(valBuf, sizeof(valBuf), INKSLIP_PSTR("%s"), tr(lang, StrId::kSettingsWifiConnected));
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
            case SettingId::kBatteryCal: {
                const int16_t mv = cfg_ ? cfg_->batteryCalibrationMv : 0;
                INKSLIP_SNPRINTF_P(valBuf, sizeof(valBuf),
                                   mv > 0 ? INKSLIP_PSTR("+%d mV") : INKSLIP_PSTR("%d mV"),
                                   static_cast<int>(mv));
                return uikit::ListItemView::stepper(tr(lang, StrId::kSettingsBatteryCal), valBuf,
                                                    gfx::icons::kBattery16);
            }
            case SettingId::kClockFormat:
                return uikit::ListItemView::selector(
                    tr(lang, StrId::kSettingsClockFormat),
                    (cfg_ && cfg_->clock12HourEnabled) ? "12h" : "24h",
                    gfx::icons::kClock16);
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
            case SettingId::kStartupScreen: {
                StrId valId = StrId::kSettingsStartupLauncher;
                if (cfg_) {
                    switch (static_cast<services::StartupScreen>(cfg_->startupScreen)) {
                        case services::StartupScreen::kReader: valId = StrId::kSettingsStartupReader; break;
                        case services::StartupScreen::kLast: valId = StrId::kSettingsStartupLast; break;
                        case services::StartupScreen::kClock: valId = StrId::kClockTitle; break;
                        case services::StartupScreen::kWeather: valId = StrId::kWeatherTitle; break;
                        case services::StartupScreen::kFiles: valId = StrId::kFilesTitle; break;
                        case services::StartupScreen::kLauncher:
                        default: break;
                    }
                }
                return uikit::ListItemView::selector(
                    tr(lang, StrId::kSettingsStartupScreen),
                    tr(lang, valId),
                    gfx::icons::kBookOpen16);
            }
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
                return uikit::ListItemView::navigation(tr(lang, StrId::kDeviceSwTitle), nullptr,
                                                       gfx::icons::kInfo16);
            case SettingId::kDiagnostics:
            default:
                return uikit::ListItemView::navigation(tr(lang, StrId::kDeviceDiagTitle), nullptr,
                                                       gfx::icons::kGauge16);
        }
    }, false);
}

uikit::ListItemView SettingsScreen::infoItem(uint16_t index, char* valBuf, size_t valCap,
                                               char* auxBuf, size_t auxCap) const {
    const auto lang = activeLang(cfg_);
    using services::i18n::StrId;
    using services::i18n::tr;
    INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("--"));
    auxBuf[0] = '\0';

    auto copyPgm = [&](const char* pgmSrc, const char* fallback) -> const char* {
        if (!pgmSrc || INKSLIP_PGM_READ_U8(pgmSrc) == 0u) return fallback;
        INKSLIP_PGM_STRNCPY(auxBuf, pgmSrc, auxCap - 1u);
        auxBuf[auxCap - 1u] = '\0';
        return auxBuf;
    };

    if (infoPage_ == 3u) {
        auto formatKb = [&](uint32_t kb, bool valid) {
            if (valid) {
                INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("%u KB"), static_cast<unsigned>(kb));
            }
        };
        auto formatCount = [&](uint32_t v) {
            INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("%u"), static_cast<unsigned>(v));
        };
        switch (index) {
            case 0: {
                // Keep labels in Flash (PROGMEM) to avoid emitting a DRAM CSWTCH table.
                static constexpr char kRtcLabels[7][5] INKSLIP_PROGMEM = {
                    "OK", "IO", "VLF", "STOP", "INV", "NOMK", "BUSY",
                };
                const uint8_t idx = rtcStatus_ < 7u ? rtcStatus_ : 4u;
                char st[6]{};
                INKSLIP_PGM_STRNCPY(st, kRtcLabels[idx], sizeof(st) - 1u);
                INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("%s e=%u"), st, static_cast<unsigned>(rtcI2cErr_));
                return {tr(lang, StrId::kDeviceDiagRtcStat), valBuf, nullptr, false, false};
            }
            case 1:
                INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("m=%02X f=%02X c=%02X"),
                                   static_cast<unsigned>(rtcMarker_), static_cast<unsigned>(rtcFlags_),
                                   static_cast<unsigned>(rtcControl_));
                return {tr(lang, StrId::kDeviceDiagRtcReg), valBuf, nullptr, false, false};
            case 2:
                if (state_ && state_->timeValid) {
                    const auto dt = telemetry::DateTime::fromSeconds(state_->utcSeconds);
#if defined(INKSLIP_INKAPP_DEVICE)
                    INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("%02u-%02u %02u:%02u T%u"),
                                       static_cast<unsigned>(dt.month), static_cast<unsigned>(dt.day),
                                       static_cast<unsigned>(dt.hour), static_cast<unsigned>(dt.minute),
                                       static_cast<unsigned>(state_->tlsClockTrusted ? 1u : 0u));
#else
                    INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("%02u-%02u %02u:%02u"),
                                       static_cast<unsigned>(dt.month), static_cast<unsigned>(dt.day),
                                       static_cast<unsigned>(dt.hour), static_cast<unsigned>(dt.minute));
#endif
                }
                return {tr(lang, StrId::kDeviceDiagUtc), valBuf, nullptr, false, false};
            case 3:
                if (diagFlags_ & services::kDiagShtOk) {
                    char tbuf[12];
                    services::WeatherStore::formatTenths(tempTenths_, tbuf, sizeof(tbuf));
                    INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("%sC %u%%"),
                                       tbuf, static_cast<unsigned>(humiPct_));
                } else {
                    INKSLIP_PGM_STRNCPY(valBuf, INKSLIP_PSTR("ERR"), valCap - 1u);
                }
                return {tr(lang, StrId::kDeviceDiagSht), valBuf, nullptr, false, false};
            case 4:
                if (diagFlags_ & services::kDiagAdcOk) {
                    INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("%umV"), static_cast<unsigned>(batMv_));
                } else {
                    INKSLIP_PGM_STRNCPY(valBuf, INKSLIP_PSTR("ERR"), valCap - 1u);
                }
                return {tr(lang, StrId::kDeviceDiagAdc), valBuf, nullptr, false, false};
            case 5:
                return {tr(lang, StrId::kDeviceSdCard),
                        tr(lang, state_ && state_->sdMounted ? StrId::kDeviceCardPresent
                                                             : StrId::kDeviceCardAbsent),
                        nullptr, false, false};
            case 6:
                if (sdMountKhz_ > 0u) {
                    INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("%ukHz"), static_cast<unsigned>(sdMountKhz_));
                }
                return {tr(lang, StrId::kDeviceDiagSdHz), valBuf, nullptr, false, false};
            case 7:
                formatCount(partCount_);
                return {tr(lang, StrId::kDeviceSdParts), valBuf, nullptr, false, false};
            case 8:
                INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("%s to=%u"),
                                   (diagFlags_ & services::kDiagPanelBusy) ? "BUSY" : "IDLE",
                                   static_cast<unsigned>(panelTimeouts_));
                return {tr(lang, StrId::kDeviceDiagPanel), valBuf, nullptr, false, false};
            case 9:
                formatCount(partialRefreshes_);
                return {tr(lang, StrId::kDevicePartialRef), valBuf, nullptr, false, false};
            case 10:
                formatCount(fullRefreshes_);
                return {tr(lang, StrId::kDeviceFullRef), valBuf, nullptr, false, false};
            case 11:
                formatCount(panelFailures_);
                return {tr(lang, StrId::kDevicePanelFail), valBuf, nullptr, false, false};
            case 12:
                INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("%s"),
                                   rightKeyPin_ == 3u ? "GPIO3" : (rightKeyPin_ == 5u ? "GPIO5" : "AUTO"));
                return {tr(lang, StrId::kSettingsRightKeyPin), valBuf, nullptr, false, false};
            case 13:
                INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("M%u R%u A%u"),
                                   static_cast<unsigned>((keyDownMask_ & 1u) != 0u),
                                   static_cast<unsigned>((keyDownMask_ & 2u) != 0u),
                                   static_cast<unsigned>((keyDownMask_ & 0x0Cu) != 0u));
                return {tr(lang, StrId::kDeviceDiagKeys), valBuf, nullptr, false, false};
            case 14:
                INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("s=%u q=%u"),
                                   static_cast<unsigned>(staleDropped_),
                                   static_cast<unsigned>(cmdOverflows_));
                return {tr(lang, StrId::kDeviceDiagStale), valBuf, nullptr, false, false};
            case 15:
                formatKb(freeHeapKb_, heapValid_);
                return {tr(lang, StrId::kDeviceFreeHeap), valBuf, nullptr, false, false};
            case 16:
                formatKb(maxBlockKb_, heapValid_);
                return {tr(lang, StrId::kDeviceMaxBlock), valBuf, nullptr, false, false};
            case 17:
                formatKb(minHeapKb_, heapValid_);
                return {tr(lang, StrId::kDeviceMinHeap), valBuf, nullptr, false, false};
            default:
                formatKb(stackKb_, stackValid_);
                return {tr(lang, StrId::kDeviceStackFree), valBuf, nullptr, false, false};
        }
    }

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
                INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("%u"), static_cast<unsigned>(partCount_));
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
            INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("v%u"), static_cast<unsigned>(api::kApiVersion));
            return {tr(lang, StrId::kDeviceApiVersion), valBuf, nullptr, false, false};
        case 3:
            INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("v%u"), static_cast<unsigned>(services::kConfigSchemaVersion));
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
            INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("%lu"), static_cast<unsigned long>(partialRefreshes_));
            return {tr(lang, StrId::kDevicePartialRef), valBuf, nullptr, false, false};
        case 11:
            INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("%lu"), static_cast<unsigned long>(fullRefreshes_));
            return {tr(lang, StrId::kDeviceFullRef), valBuf, nullptr, false, false};
        case 12:
            INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("%lu"), static_cast<unsigned long>(panelFailures_));
            return {tr(lang, StrId::kDevicePanelFail), valBuf, nullptr, false, false};
        case 13:
            INKSLIP_SNPRINTF_P(valBuf, valCap, INKSLIP_PSTR("%lu"), static_cast<unsigned long>(cmdOverflows_));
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
