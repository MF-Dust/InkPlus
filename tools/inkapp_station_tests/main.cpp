#include <cstdio>
#include <cstring>

#include "app_runtime.h"
#include "net/device_inkapp_get.h"
#include "net/inkapp_wire.h"
#include <algorithm>
#include "net/network_transport.h"
#include "net/transfer_server.h"
#include "net/weather_sync.h"
#include "platform/platform_hal.h"

namespace {
bool gTransferActive = false;
bool gWeatherActive = false;
unsigned gStopNetworkCalls = 0;
uint32_t gNowMs = 1000u;

#define CHECK(expr) do { if (!(expr)) { \
    std::fprintf(stderr, "CHECK failed at line %d: %s\n", __LINE__, #expr); return false; } } while (0)

void resetFixture() {
    WiFi = FakeWiFi{};
    gTransferActive = false;
    gWeatherActive = false;
    gStopNetworkCalls = 0;
    gNowMs = 1000u;
    now = 0u;
}

void setCredentials(runtime::AppRuntime& rt, const char* ssid, const char* pass) {
    std::strncpy(rt.config().wifiSsid, ssid, sizeof(rt.config().wifiSsid) - 1u);
    rt.config().wifiSsid[sizeof(rt.config().wifiSsid) - 1u] = '\0';
    std::strncpy(rt.config().wifiPassword, pass, sizeof(rt.config().wifiPassword) - 1u);
    rt.config().wifiPassword[sizeof(rt.config().wifiPassword) - 1u] = '\0';
}

bool testIdleAndMissingConfig() {
    resetFixture();
    runtime::AppRuntime rt(core::kCapWifi);
    net::InkappStation station(rt);
    static_assert(sizeof(net::InkappStation) <= 64u, "STA controller must stay scalar-sized");

    CHECK(!station.active());
    CHECK(station.poll() == runtime::inkapp::Code::kOffline);
    station.stop();
    CHECK(gStopNetworkCalls == 0u);

    CHECK(station.begin() == runtime::inkapp::Code::kOffline);
    CHECK(!station.active());
    CHECK(WiFi.beginCalls == 0u);

    setCredentials(rt, "test-net", "secret-pass");
    rt.mutableState().boardCaps = core::kCapNone;
    CHECK(station.begin() == runtime::inkapp::Code::kOffline);
    CHECK(WiFi.beginCalls == 0u);
    return true;
}

bool testOccupiedRadio() {
    resetFixture();
    runtime::AppRuntime rt(core::kCapWifi);
    setCredentials(rt, "test-net", "secret-pass");
    net::InkappStation station(rt);

    gTransferActive = true;
    CHECK(station.begin() == runtime::inkapp::Code::kBusy);
    CHECK(!station.active());
    CHECK(WiFi.beginCalls == 0u);
    gTransferActive = false;
    gWeatherActive = true;
    CHECK(station.begin() == runtime::inkapp::Code::kBusy);
    CHECK(!station.active());
    CHECK(WiFi.beginCalls == 0u);
    gWeatherActive = false;

    CHECK(station.begin() == runtime::inkapp::Code::kOk);
    CHECK(station.begin() == runtime::inkapp::Code::kBusy);
    CHECK(WiFi.beginCalls == 1u);
    station.stop();
    return true;
}

bool testOwnedLifecycleAndConfigUntouched() {
    resetFixture();
    runtime::AppRuntime rt(core::kCapWifi);
    setCredentials(rt, "test-net", "secret-pass");
    services::Config before;
    std::memcpy(&before, &rt.config(), sizeof(before));
    net::InkappStation station(rt);

    CHECK(station.begin() == runtime::inkapp::Code::kOk);
    CHECK(station.active());
    CHECK(WiFi.beginCalls == 1u);
    CHECK(WiFi.lastSsid == before.wifiSsid);
    CHECK(WiFi.lastPassword == before.wifiPassword);
    CHECK(WiFi.getMode() == WIFI_STA);
    CHECK(WiFi.persistentSetting == false);
    CHECK(WiFi.softApCalls == 0u);
    CHECK(gStopNetworkCalls == 0u);

    CHECK(station.poll() == runtime::inkapp::Code::kBusy);
    CHECK(station.poll() == runtime::inkapp::Code::kBusy);
    CHECK(WiFi.beginCalls == 1u);
    WiFi.connected = true;
    CHECK(station.poll() == runtime::inkapp::Code::kOk);
    CHECK(station.active());
    station.stop();
    station.stop();
    CHECK(!station.active());
    CHECK(gStopNetworkCalls == 1u);
    CHECK(WiFi.getMode() == WIFI_OFF);
    CHECK(!WiFi.connected);
    CHECK(WiFi.softApCalls == 0u);
    CHECK(std::memcmp(&before, &rt.config(), sizeof(before)) == 0);

    // An open network and recovery after a link drop work without persisting credentials.
    setCredentials(rt, "open-net", "");
    CHECK(station.begin() == runtime::inkapp::Code::kOk);
    CHECK(WiFi.beginCalls == 2u);
    CHECK(WiFi.lastPassword.empty());
    WiFi.connected = true;
    CHECK(station.poll() == runtime::inkapp::Code::kOk);
    WiFi.connected = false;
    CHECK(station.poll() == runtime::inkapp::Code::kOffline);
    CHECK(station.active() && gStopNetworkCalls == 1u);
    station.stop();
    CHECK(!station.active());
    CHECK(gStopNetworkCalls == 2u);
    CHECK(std::strcmp(rt.config().wifiSsid, "open-net") == 0);
    CHECK(rt.config().wifiPassword[0] == '\0');
    return true;
}

bool testBorrowedRadioNotSlept() {
    resetFixture();
    runtime::AppRuntime rt(core::kCapWifi);
    setCredentials(rt, "test-net", "secret-pass");
    net::InkappStation station(rt);

    WiFi.mode(WIFI_STA);
    WiFi.connected = true;
    CHECK(station.begin() == runtime::inkapp::Code::kOk);
    CHECK(station.active());
    CHECK(WiFi.beginCalls == 0u);
    CHECK(station.poll() == runtime::inkapp::Code::kOk);
    station.stop();
    CHECK(!station.active());
    CHECK(gStopNetworkCalls == 0u);
    CHECK(WiFi.connected);
    CHECK(WiFi.getMode() == WIFI_STA);

    CHECK(station.begin() == runtime::inkapp::Code::kOk);
    WiFi.connected = false;
    CHECK(station.poll() == runtime::inkapp::Code::kOffline);
    CHECK(station.active());
    station.stop();
    CHECK(!station.active());
    CHECK(gStopNetworkCalls == 0u);
    CHECK(WiFi.getMode() == WIFI_STA);
    return true;
}

bool testConnectTimeoutAndWraparound() {
    resetFixture();
    gNowMs = 0xFFFFFF00u;
    now = 0xFFFFFF00u;
    runtime::AppRuntime rt(core::kCapWifi);
    setCredentials(rt, "test-net", "secret-pass");
    net::InkappStation station(rt);

    CHECK(station.begin() == runtime::inkapp::Code::kOk);
    const uint32_t deadline = gNowMs + 15000u;
    gNowMs = deadline - 1u;
    now = gNowMs;
    CHECK(station.poll() == runtime::inkapp::Code::kBusy);
    CHECK(station.active());
    CHECK(gStopNetworkCalls == 0u);
    gNowMs = deadline;
    now = gNowMs;
    CHECK(station.poll() == runtime::inkapp::Code::kOffline);
    CHECK(station.active() && gStopNetworkCalls == 0u);
    station.stop();
    CHECK(!station.active());
    CHECK(gStopNetworkCalls == 1u);
    return true;
}

}  // namespace

namespace platform {
uint32_t millisNow() { return gNowMs; }
void stopNetwork() {
    ++gStopNetworkCalls;
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
}
}  // namespace platform

namespace net {
bool transferActive() { return gTransferActive; }
bool transferOnSelectedWifi() { return gTransferActive; }
bool weatherSyncActive() { return gWeatherActive; }
}  // namespace net

// Real STA controller and GET coordinator; only the Wi-Fi and wire are fakes.
namespace {
using Code = runtime::inkapp::Code;
struct Trace {
    std::string sent, reply;
    size_t cursor = 0;
    unsigned connects = 0;
    bool tls = false, open = false, stoppedAfterRadio = false;
    Code handshake = Code::kOk;
} trace;
}

namespace net {
Code InkappWire::connect(const char* host, uint16_t port, bool tls, uint64_t utc) {
    if (std::strcmp(host, "example.org") || port != (tls ? 443 : 808) || (tls && !utc)) return Code::kInvalid;
    trace.tls = tls;
    trace.open = true;
    return ++trace.connects == 1 ? Code::kBusy : trace.handshake;
}
int InkappWire::send(const uint8_t* p, size_t n) {
    if (!trace.open) return -2;
    n = std::min<size_t>(n, 7);
    trace.sent.append(reinterpret_cast<const char*>(p), n);
    return int(n);
}
int InkappWire::receive(uint8_t* out, size_t cap) {
    if (!trace.open) return -2;
    const size_t n = std::min({cap, size_t(3), trace.reply.size() - trace.cursor});
    if (!n) return -1;
    std::memcpy(out, trace.reply.data() + trace.cursor, n);
    trace.cursor += n;
    return int(n);
}
void InkappWire::stop() {
    if (trace.open && WiFi.getMode() == WIFI_OFF) trace.stoppedAfterRadio = true;
    trace.open = false;
}
}  // namespace net

bool testDeviceGet() {
    resetFixture();
    runtime::AppRuntime rt;
    setCredentials(rt, "test-net", "");
    auto& st = rt.mutableState();
    st.utcSeconds = 1767225600;
    st.nowMs = UINT32_MAX - 40;
    net::DeviceInkappGet https(rt, "https://example.org"), http(rt, "http://example.org:808");
    uint8_t dst[96]{};
    Code code{};
    uint16_t status = 0;
    uint32_t size = 0;
    auto begin = [&](net::DeviceInkappGet& get, std::string url, unsigned timeout = 120) {
        trace = {};
        return get.begin({url.data(), uint32_t(url.size())}, timeout, dst, sizeof(dst));
    };
    auto finish = [&](net::DeviceInkappGet& get, Code expected) {
        for (unsigned i = 0; i < 140 && !get.poll(code, status, size); ++i) {
            get.tick(st.nowMs + i);
            if (i == 0) WiFi.connected = true;
        }
        CHECK(get.poll(code, status, size) && code == expected && !trace.open);
        CHECK(!trace.stoppedAfterRadio);
        if (expected != Code::kOk) CHECK(!status && !size);
        get.stop();
        CHECK(!get.active());
        return true;
    };
    const char* url = "https://example.org/a?b";
    CHECK(begin(https, url) == Code::kTls);
    st.timeValid = true;
    CHECK(begin(https, url) == Code::kTls);
    st.tlsClockTrusted = true;
    CHECK(begin(https, "https://example.org.invalid/a") == Code::kDenied);
    CHECK(begin(https, "http://example.org/") == Code::kDenied);
    CHECK(begin(https, "https://example.org/a\r\n") == Code::kInvalid);
    CHECK(!WiFi.beginCalls);
    gTransferActive = true;
    CHECK(begin(https, url) == Code::kOk && finish(https, Code::kBusy));
    CHECK(!WiFi.beginCalls && !trace.connects);
    gTransferActive = false;
    WiFi.connected = false;
    CHECK(begin(https, url) == Code::kOk);
    trace.handshake = Code::kTls;
    CHECK(finish(https, Code::kTls) && trace.sent.empty() && trace.connects == 2 && trace.tls);
    CHECK(begin(https, url, 2) == Code::kOk && finish(https, Code::kTimeout));
    CHECK(begin(https, url) == Code::kOk);
    https.tick(st.nowMs);
    WiFi.connected = true;
    https.tick(st.nowMs + 1);
    CHECK(trace.open);
    https.stop();
    CHECK(https.poll(code, status, size) && code == Code::kCancelled && !trace.open);
    CHECK(!trace.stoppedAfterRadio);
    CHECK(begin(https, url) == Code::kOk);
    https.tick(st.nowMs);
    WiFi.connected = true;
    https.tick(st.nowMs + 1);
    WiFi.connected = false;
    https.tick(st.nowMs + 2);
    CHECK(finish(https, Code::kOffline));
    CHECK(begin(https, url) == Code::kOk);
    trace.reply = "HTTP/1.1 200 OK\r\nContent-Length: 7\r\n\r\nshort";
    CHECK(finish(https, Code::kIo));
    CHECK(begin(https, url) == Code::kOk);
    trace.reply = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n4\r\nNEWS\r\n0\r\n\r\n";
    CHECK(finish(https, Code::kOk) && status == 200 && size == 4 && !std::memcmp(dst, "NEWS", 4));
    CHECK(trace.sent == "GET /a?b HTTP/1.1\r\nHost: example.org\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n");
    st.tlsClockTrusted = false;
    CHECK(begin(http, "http://example.org:808?q") == Code::kOk);
    trace.reply = "HTTP/1.1 302 Found\r\nLocation: https://example.org\r\nContent-Length: 0\r\n\r\n";
    CHECK(finish(http, Code::kOk) && status == 302 && !size && !trace.tls && trace.connects == 2);
    CHECK(trace.sent.find("GET /?q HTTP/1.1\r\nHost: example.org:808\r\n") == 0);
    std::string longest = "http://example.org:808?";
    longest.resize(vfs::MountTable::kMaxPathLen - 1, 'a');
    CHECK(begin(http, longest + "x") == Code::kQuota);
    CHECK(begin(http, longest) == Code::kOk);
    trace.reply = "HTTP/1.1 204 Empty\r\n\r\n";
    CHECK(finish(http, Code::kOk));
    CHECK(trace.sent == "GET /" + longest.substr(std::strlen(http.origin)) + " HTTP/1.1\r\nHost: example.org:808\r\n"
                        "Accept-Encoding: identity\r\nConnection: close\r\n\r\n");
    return true;
}

int main() {
    if (!testIdleAndMissingConfig() || !testOccupiedRadio() ||
        !testOwnedLifecycleAndConfigUntouched() || !testBorrowedRadioNotSlept() ||
        !testConnectTimeoutAndWraparound() || !testDeviceGet()) return 1;
    return 0;
}
