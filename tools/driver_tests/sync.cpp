#include <cassert>
#include <cstring>
#include "ESP8266WiFi.h"
#include "WiFiClient.h"
#include "coredecls.h"
#include "lwip/apps/sntp.h"
#include "apps_registry.h"
#include "net/transfer_server.h"
#include "net/weather_sync.h"

namespace platform {
unsigned stopNetworkCalls = 0;
void stopNetwork() {
    ++stopNetworkCalls;
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
}
}  // namespace platform

namespace net {
static bool transferSta = false;
bool transferActive() { return transferSta; }
bool transferOnSelectedWifi() { return transferSta; }
}  // namespace net

int main() {
    vfs::MountTable fs;
    runtime::AppRuntime rt;
    static unsigned writes = 0;
    runtime::RuntimeHooks hooks{};
    hooks.onSyncUtcSeconds = [](void*, uint64_t) { ++writes; return true; };
    hooks.onRequestTimeSync = [](void*, bool manual) { net::requestTimeSync(manual); };
    hooks.onRequestWeatherSync = [](void*, bool manual) { net::requestWeatherSync(manual); };
    rt.init(&fs, core::kCapWifi, hooks);
    apps::registerAllApps(rt);
    auto& cfg = rt.config();
    cfg.wifiAutoConnectEnabled = false;  // TransferMode only
    std::strcpy(cfg.wifiSsid, "first");
    std::strcpy(cfg.wifiPassword, "test-only");
    std::strcpy(cfg.ntpServer, "time.invalid");
    rt.start({0, 0, 296, 128}, 1);
    using A = core::Action;
    auto act = [&](A a) { rt.dispatchEvent(core::Event::makeAction(a, ++now)); };
    auto tick = [&] { net::tickWeatherSync(rt, ++now); };
    auto connect = [&] {
        const auto calls = WiFi.connections;
        tick();
        assert(WiFi.connections == calls + 1 && WiFi.ssid == cfg.wifiSsid && WiFi.password == cfg.wifiPassword);
        WiFi.connected = true;
        tick();
    };
    act(A::kNext);
    act(A::kConfirm);
    tick();
    assert(!WiFi.connections);  // Both automatic switches off
    act(A::kNext);
    connect();
    assert(fakeServer == cfg.ntpServer && WiFiClient::request.empty());
    fakeTimeCallback(false);
    tick();
    assert(!writes);  // A previous system timestamp is not a fresh SNTP response
    fakeTimeCallback(true);
    tick();
    assert(writes == 1 && fakeServer.empty() && !WiFi.connected && !net::weatherSyncActive());

    std::strcpy(cfg.wifiSsid, "second");
    cfg.wifiPassword[0] = 0;
    cfg.autoTimeSyncEnabled = true;
    act(A::kConfirm);
    tick();
    assert(WiFi.connections == 1);
    act(A::kConfirm);
    connect();
    now += 20001;
    tick();
    assert(writes == 1 && !WiFi.connected && fakeServer.empty());

    cfg.weatherProvider = static_cast<uint8_t>(services::WeatherProvider::kCustomHttp);
    std::strcpy(cfg.weatherLocation, "http://weather.invalid/check");
    cfg.weatherSyncEnabled = true;
    act(A::kConfirm);
    connect();
    assert(WiFiClient::request.find("GET /check ") == 0);
    tick();
    assert(!WiFi.connected && rt.state().weatherSync.state == services::WeatherSyncState::kError);
    act(A::kNext);
    tick();
    now += 15001;
    tick();
    assert(rt.state().weatherSync.error == services::WeatherSyncError::kWifiTimeout);
    act(A::kConfirm);
    connect();
    tick();  // HTTP failure leaves the independent SNTP request running.
    assert(WiFi.connected && !fakeServer.empty());
    fakeTimeCallback(true);
    tick();
    assert(writes == 2 && !WiFi.connected);
    act(A::kNext);
    connect();
    act(A::kHome);
    tick();
    assert(!WiFi.connected && fakeServer.empty());
    cfg.wifiSsid[0] = 0;
    const auto calls = WiFi.connections;
    act(A::kNext);
    act(A::kConfirm);
    assert(rt.topScreen()->appId() == core::AppId::kWeather);
    tick();
    assert(WiFi.connections == calls);
    act(A::kConfirm);
    assert(rt.topScreen()->appId() == core::AppId::kClock);
    tick();
    assert(WiFi.connections == calls);

    // The borrowed HTTP connection is still active when the clock resumes.
    // Its teardown must not consume the new clock and weather requests.
    std::strcpy(cfg.wifiSsid, "second");
    assert(rt.commands().push(core::Command::simple(core::CommandType::kEnterTransfer)));
    rt.processCommands();
    assert(rt.state().transferActive);
    net::transferSta = true;
    net::requestWeatherSync(true);
    tick();
    assert(net::weatherSyncActive() && WiFi.connections == calls);
    WiFiClient::request.clear();
    std::strcpy(cfg.wifiSsid, "third");
    std::strcpy(cfg.wifiPassword, "new-fixture");
    assert(rt.commands().push(core::Command::simple(core::CommandType::kExitTransfer)));
    rt.processCommands();
    net::transferSta = false;
    connect();
    assert(fakeServer == cfg.ntpServer && WiFiClient::request.find("GET /check ") == 0);
    fakeTimeCallback(true);
    tick();
    assert(writes == 3 && !WiFi.connected && !net::weatherSyncActive());
    std::puts("PASS selected Wi-Fi, clock and weather entry, manual sync, timeout and cancellation");
}
