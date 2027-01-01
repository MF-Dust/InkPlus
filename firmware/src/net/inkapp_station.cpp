#include "net/inkapp_station.h"

#if defined(INKSLIP_INKAPP_DEVICE) && !defined(INKSLIP_A7_SIM)

#include "app_runtime.h"
#include "net/network_transport.h"
#include "net/transfer_server.h"
#include "net/weather_sync.h"

namespace net {

namespace {
constexpr uint32_t kStaConnectTimeoutMs = 15000u;
}

InkappStation::InkappStation(runtime::AppRuntime& rt) : rt_(rt) {}

runtime::inkapp::Code InkappStation::begin() {
    using Code = runtime::inkapp::Code;
    if (active_) return Code::kBusy;

    const auto& cfg = rt_.config();
    if (!(rt_.state().boardCaps & core::kCapWifi) || cfg.wifiSsid[0] == '\0') {
        return Code::kOffline;
    }
    if (transferActive() || weatherSyncActive()) return Code::kBusy;

    // A link left connected by another non-exclusive owner is borrowed, never powered off on exit.
    if (radio.status() == WL_CONNECTED) {
        active_ = true;
        ownsRadio_ = false;
        connected_ = true;
        deadlineMs_ = 0u;
        return Code::kOk;
    }

    startStation(cfg.wifiSsid, cfg.wifiPassword);
    active_ = true;
    ownsRadio_ = true;
    connected_ = false;
    deadlineMs_ = platform::millisNow() + kStaConnectTimeoutMs;
    return Code::kOk;
}

runtime::inkapp::Code InkappStation::poll() {
    using Code = runtime::inkapp::Code;
    if (!active_) return Code::kOffline;

    if (radio.status() == WL_CONNECTED) {
        connected_ = true;
        return Code::kOk;
    }
    if (connected_ || static_cast<int32_t>(platform::millisNow() - deadlineMs_) >= 0)
        return Code::kOffline;
    return Code::kBusy;
}

void InkappStation::stop() {
    if (active_ && ownsRadio_) sleepRadio();
    active_ = false;
    ownsRadio_ = false;
    connected_ = false;
    deadlineMs_ = 0u;
}

bool InkappStation::active() const { return active_; }

}  // namespace net

#endif
