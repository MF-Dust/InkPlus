#include "net/rss_sync.h"
#include "work_arena.h"
#include "config_generated.h"
#include "weather_provider.h"
#include "progmem.h"

#include <Arduino.h>
#include "net/network_transport.h"
#include <new>

namespace net {
namespace {
using runtime::RssPhase;
using runtime::RssWorkspace;

struct Session {
    TcpClient client;
    uint32_t generation;
    uint32_t deadline;
    bool requested = false;
    bool statusOk = false;
    uint16_t lineBytes = 0;
    uint32_t expected = 0;
    uint16_t headerBytes = 0;
};
Session* session = nullptr;

bool sendRequest(TcpClient& client, RssWorkspace& ws) {
    const char* authority = ws.config.relay + 7;  // validated http://
    const char* path = std::strchr(authority, '/');
    char host[sizeof(ws.config.relay)];
    const size_t length = path ? size_t(path - authority) : std::strlen(authority);
    std::memcpy(host, authority, length);
    host[length] = 0;
    auto& scratch = ws.window.bytes;
    constexpr size_t encodedCap = services::RssConfig::kMaxUrl * 3 + 1;
    constexpr size_t requestCap = sizeof(scratch) - encodedCap;
    char* encoded = scratch + requestCap;
    if (!services::urlEncodePercent(ws.feeds[ws.slot].url, encoded, encodedCap)) return false;
    const char* id = ws.requestedId();
    const int n = INKSLIP_SNPRINTF_P(scratch, requestCap,
        INKSLIP_PSTR("GET %s?k=%s&u=%s%s%s HTTP/1.0\r\nHost: %s\r\nUser-Agent: InkSlip/2\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n"),
        path ? path : "/", ws.config.key, encoded, id ? "&id=" : "", id ? id : "", host);
    if (n <= 0 || size_t(n) >= requestCap) return false;
#if defined(FIRMWARE_TARGET_ESP8266)
    client.setTimeout(3000u);
    if (!client.connect(host, 80)) return false;
#else
    if (!client.connect(host, 80, 3000)) return false;
#endif
    return client.write(reinterpret_cast<uint8_t*>(scratch), n) == size_t(n);
}

// HTTP/1.0 uses connection-close framing. Also enforce Content-Length when
// supplied, in addition to the independent length in the A7RSS1 envelope.
bool acceptHeader(Session& s, char* line) {
    if (!s.statusOk) {
        if (s.lineBytes < 12 || (line[12] && line[12] != ' ')) return false;
        line[12] = 0;
        s.statusOk = !INKSLIP_PGM_STRCMP(line, INKSLIP_PSTR("HTTP/1.0 200")) ||
                     !INKSLIP_PGM_STRCMP(line, INKSLIP_PSTR("HTTP/1.1 200"));
        return s.statusOk;
    }
    char* value = std::strchr(line, ':');
    if (!value) return false;
    *value++ = 0;
    for (char* c = line; *c; ++c) {
        if (*c >= 'A' && *c <= 'Z') *c += 'a' - 'A';
    }
    if (!INKSLIP_PGM_STRCMP(line, INKSLIP_PSTR("transfer-encoding"))) return false;
    if (INKSLIP_PGM_STRCMP(line, INKSLIP_PSTR("content-length"))) return true;
    if (s.expected) return false;
    while (*value == ' ' || *value == '\t') ++value;
    for (; *value; ++value) {
        if (*value < '0' || *value > '9') return false;
        s.expected = s.expected * 10 + *value - '0';
        if (s.expected > services::RssIndex::kMaxBytes) return false;
    }
    return s.expected != 0;
}

bool advance(Session& s, RssWorkspace& ws, vfs::MountTable& fs, uint32_t now) {
    if (static_cast<int32_t>(now - s.deadline) >= 0) return false;
    auto& client = s.client;
    if (ws.phase == RssPhase::kConnecting) {
        if (radio.status() != WL_CONNECTED) return true;
        ws.phase = RssPhase::kWaiting;
        s.deadline = now + 20000;
        return true;
    }
    if (ws.phase == RssPhase::kWaiting) {
        if (!s.requested) {
            if (!sendRequest(client, ws)) return false;
            s.requested = true;
            return true;
        }
        for (unsigned i = 0; i < 256 && client.available() > 0; ++i) {
            const int ch = client.read();
            if (ch <= 0 || ++s.headerBytes > 4096) return false;
            char* line = ws.window.bytes;
            if (ch != '\n') {
                if (s.lineBytes + 1u >= sizeof(ws.window.bytes)) return false;
                line[s.lineBytes++] = static_cast<char>(ch);
                continue;
            }
            if (!s.lineBytes || line[--s.lineBytes] != '\r') return false;
            line[s.lineBytes] = 0;
            if (s.lineBytes) {
                if (!acceptHeader(s, line)) return false;
                s.lineBytes = 0;
            } else {
                if (!s.statusOk || !ws.update.begin(fs, ws.feeds[ws.slot].url,
                                                   ws.requestedId(), ws.fetchingBank)) return false;
                ws.phase = RssPhase::kDownloading;
                s.deadline = now + 60000;
                return true;
            }
        }
        return client.available() || client.connected();
    }
    const int available = client.available();
    if (available > 0) {
        auto* bytes = reinterpret_cast<uint8_t*>(ws.window.bytes);
        const int got = client.read(bytes, available < 512 ? available : 512);
        return got > 0 && ws.update.append(bytes, got);
    }
    if (client.connected()) return true;
    if (s.expected && ws.update.received() != s.expected) return false;
    static_assert(sizeof(ws.window.bytes) >= sizeof(services::RssIndex::rows));
    if (!ws.update.finish(ws.feeds[ws.slot].url, ws.window.bytes, sizeof(ws.window.bytes))) return false;
    ws.phase = RssPhase::kChecking;
    return true;
}

}  // namespace

void stopRssSync() {
    if (!session) return;
    session->client.stop();
    delete session;
    session = nullptr;
    sleepRadio();
}

bool tickRssSync(runtime::WorkArena& arena, vfs::MountTable& fs, const services::Config& cfg, uint32_t now) {
    auto* ws = arena.rss();
    if (session && (!ws || session->generation != arena.generation() ||
                    ws->phase == RssPhase::kIdle || ws->phase == RssPhase::kRequested)) stopRssSync();
    if (!ws) return false;
    if (ws->phase == RssPhase::kRequested) {
        session = new (std::nothrow) Session();
        if (!session) {
            ws->phase = RssPhase::kFailed;
            return false;
        }
        session->generation = arena.generation();
        session->deadline = now + 15000;
        if (!cfg.wifiSsid[0]) {
            stopRssSync();
            ws->phase = RssPhase::kFailed;
            return false;
        }
        startStation(cfg.wifiSsid, cfg.wifiPassword);
        ws->phase = RssPhase::kConnecting;
    } else if (ws->phase == RssPhase::kChecking) {
        using Result = services::RssUpdate::Result;
        const auto result = ws->update.verifyStep(ws->slot, ws->window.bytes, 512);
        if (result != Result::kPending)
            ws->phase = result == Result::kPublished ? RssPhase::kSuccess : RssPhase::kFailed;
    } else if (session) {
        if (!advance(*session, *ws, fs, now)) {
            ws->update.cancel();
            ws->phase = RssPhase::kFailed;
        }
        if (ws->phase == RssPhase::kFailed || ws->phase == RssPhase::kChecking) stopRssSync();
    }
    return session || ws->phase == RssPhase::kChecking;
}

}  // namespace net
