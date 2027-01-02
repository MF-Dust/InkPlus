#pragma once

#include <cstdint>
#include "auto_turn.h"
#include "command_queue.h"
#include "compositor.h"
#include "config_generated.h"
#include "cooperative_task.h"
#include "events.h"
#include "layer.h"
#include "mount_table.h"
#include "overlay_slot.h"
#include "reading_run.h"
#include "telemetry.h"
#include "types.h"
#include "utf8.h"
#include "weather_cache.h"
#include "weather_provider.h"
#include "work_arena.h"
#include "diagnostics.h"

namespace runtime {

// Read-only runtime snapshot exposed to Screens (ADR-0004).
// All fields zero-initialized so static AppRuntime stays in .bss (ADR-0011).
struct AppState {
    uint64_t utcSeconds = 0;
    services::WeatherSyncStatus weatherSync{};
    uint32_t nowMs = 0;
    float batteryVolts = 0.0f;
    float indoorTempC = 0.0f;
    float indoorHumiPct = 0.0f;
    uint32_t readingRunSeconds = 0u;
    uint32_t readingRunPages = 0u;
    core::BoardCaps boardCaps = core::kCapNone;
    uint16_t indoorSampleGen = 0u;
    uint16_t weatherGen = 0u;
    uint16_t autoTurnSeconds = 0u;
    services::IndoorRangeTracker indoorRange{};
    BoardInfo boardInfo{};
    bool timeValid = false;
    bool rtcBacked = false;
#if defined(INKSLIP_INKAPP_DEVICE)
    bool tlsClockTrusted = false; // Confirmed locally or by the paired console this boot.
#endif
    uint8_t batteryPct = 0;
    bool batteryValid = false;
    bool indoorValid = false;
    uint8_t indoorConsecutiveFailures = 0u;
    bool sdMounted = false;
    bool transferActive = false;
    bool wifiConnected = false;
    bool wifiConnecting = false;
    int8_t wifiRssi = 0;
    char wifiIp[16]{};
    bool autoTurnActive = false;
    services::WeatherSnapshot weather{};
};

class AppRegistry;

struct ScreenContext {
    const AppState& state;
    services::Config& config;
    core::CommandQueue<8>& commands;
    compositor::Compositor& compositor;
    uikit::OverlaySlot& overlaySlot;
    vfs::MountTable& vfs;
    WorkArena& arena;
    const AppRegistry& registry;
    core::TaskRunner& tasks;
    services::ReadingRun& readingRun;
    services::AutoTurnController& autoTurn;
    uint32_t screenGeneration;
    core::ISdStorage* sdStorage;
    void (*sampleDiagnosticsFn)(void*, services::DiagnosticsSnapshot&, bool) = nullptr;
    void* diagOwner = nullptr;
    // Borrowed from the current OpenBook command for onEnter() only.
    const char* requestedBookPath = nullptr;
#if defined(INKSLIP_INKAPP_GET)
    inkapp::IHttpGet* inkappGet = nullptr;
#else
    static constexpr inkapp::IHttpGet* inkappGet = nullptr;
#endif

    bool updateDiagnostics(services::DiagnosticsSnapshot& out, bool probeHardware = false) const {
        if (!sampleDiagnosticsFn) return false;
        sampleDiagnosticsFn(diagOwner, out, probeHardware);
        return true;
    }
};

// Base interface for all top-level and pushed Screens (GLOSSARY: Screen, ADR-0014).
class IScreen : public compositor::ILayer {
public:
    ~IScreen() override = default;

    virtual core::AppId appId() const = 0;
    virtual core::SleepPolicy sleepPolicy() const = 0;
    virtual bool wantsSystemBar() const { return true; }
    virtual bool wantsSystemBarClock() const { return true; }
    virtual bool wantsIndoorSensor() const { return false; }
    virtual bool wantsPortrait() const { return false; }
    virtual bool wantsQuickHold() const { return false; }
    virtual const char* barTitle() const { return "InkSlip"; }
    // Writes the SystemBar title into a caller-owned stack buffer (default: barTitle()).
    // Screens with dynamic subtitles (e.g. city name) override this to avoid extra .bss buffers.
    virtual void formatBarTitle(char* out, size_t cap) const {
        gfx::copyUtf8Truncated(out, cap, barTitle());
    }

    // Lifecycle hooks (ADR-0014):
    // - onEnter: pushed onto stack (initial activation).
    // - onSuspend: another Screen pushed above, or entering TransferMode / Sleep.
    //              Must release WorkArena handle; preserves screen-local state.
    // - onResume: top Screen above popped or returning from suspension.
    //             Re-acquires WorkArena and rebuilds disposable caches on demand.
    // - onExit: permanently popped/replaced from stack. Releases WorkArena and clears state.
    // - persistBeforeModeChange: called before navigation, TransferMode or sleep. A failure vetoes the transition.
    //                            Return false to abort transition and preserve recoverable state.
    virtual void onEnter(ScreenContext& /*ctx*/) {}
    virtual void onSuspend(ScreenContext& /*ctx*/) {}
    virtual void onResume(ScreenContext& /*ctx*/) {}
    virtual void onExit(ScreenContext& /*ctx*/) {}
    virtual bool persistBeforeModeChange(ScreenContext& /*ctx*/) { return true; }
    virtual void onEvent(const core::Event& ev, ScreenContext& ctx) = 0;

    core::Rect bounds(core::Rect viewport) const override { return viewport; }
};

}  // namespace runtime
