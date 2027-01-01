#if defined(INKSLIP_INKAPP_DEVICE)
#include "net/device_inkapp_get.h"
#include "net/inkapp_http.h"
#include "net/inkapp_wire.h"
#include "app_runtime.h"
#include "telemetry.h"
#include <cstdio>
#include <cstring>
#include <new>

namespace net {

struct DeviceInkappGet::Request {
    Request(uint8_t* dst, uint32_t cap) : response(dst, cap) {}
    InkappHttp response;
    InkappWire wire;
    uint32_t deadline;
    uint16_t port, length, sent = 0;
    Code result = Code::kBusy;
    bool tls, connected = false, finished = false;
    char host[16]; // 22 bytes including the scheme on the grant sheet.
    // The authority moves from the URL to Host. Worst case: http://, a
    // query-only target (extra slash) and the terminating NUL from kMaxPathLen.
    char message[vfs::MountTable::kMaxPathLen - sizeof("http://") +
                 sizeof("GET / HTTP/1.1\r\nHost: \r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n")];
};

DeviceInkappGet::Code DeviceInkappGet::begin(runtime::inkapp::Text url, uint32_t timeoutMs,
                                            uint8_t* dst, uint32_t capacity) {
    if (active()) return Code::kBusy;
    if (!origin || !url.data || !dst || !timeoutMs || timeoutMs > runtime::inkapp::ForegroundHost::kMaxDelayMs)
        return Code::kInvalid;
    const size_t n = std::strlen(origin);
    const bool tls = !std::strncmp(origin, "https://", 8);
    const unsigned scheme = tls ? 8 : 7;
    if ((!tls && std::strncmp(origin, "http://", 7)) || n <= scheme || n > 22 || url.size < n ||
        std::memcmp(url.data, origin, n) || (url.size > n && url.data[n] != '/' && url.data[n] != '?'))
        return Code::kDenied;
    if (url.size >= vfs::MountTable::kMaxPathLen) return Code::kQuota;
    for (unsigned i = n; i < url.size; ++i) {
        const uint8_t c = url.data[i];
        if (c <= 32 || c == 127 || c == '#' || c == '\\') return Code::kInvalid;
    }
    const auto& state = rt_.state();
    if (tls && (!state.tlsClockTrusted || !state.timeValid || state.utcSeconds < telemetry::kMinUnixSec ||
                state.utcSeconds > telemetry::kMaxUnixSec)) return Code::kTls;
    const char* authority = origin + scheme;
    const char* colon = std::strchr(authority, ':');
    const size_t hostBytes = (colon ? colon : origin + n) - authority;
    if (!hostBytes || hostBytes >= sizeof(Request::host)) return Code::kInvalid;
    unsigned port = tls ? 443 : 80;
    if (colon) {
        port = 0;
        while (*++colon) {
            if (*colon < '0' || *colon > '9') return Code::kInvalid;
            port = port * 10 + *colon - '0';
            if (port > 65535) return Code::kInvalid;
        }
        if (!port) return Code::kInvalid;
    }
    auto* r = new (std::nothrow) Request(dst, capacity);
    if (!r) return Code::kQuota;
    r->tls = tls;
    r->port = port;
    r->deadline = state.nowMs + timeoutMs;
    std::memcpy(r->host, authority, hostBytes);
    r->host[hostBytes] = 0;
    const int length = INKSLIP_SNPRINTF_P(r->message, sizeof(r->message),
        INKSLIP_PSTR("GET %s%.*s HTTP/1.1\r\nHost: %s\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n"),
        url.size == n || url.data[n] == '?' ? "/" : "", int(url.size - n), url.data + n, authority);
    if (length <= 0 || size_t(length) >= sizeof(r->message)) {
        delete r;
        return Code::kQuota;
    }
    r->length = length;
    request_ = r;
    return Code::kOk;
}

DeviceInkappGet::Code DeviceInkappGet::advance(Request& r) {
    const Code link = station_.poll();
    if (link != Code::kOk) return link;
    if (!r.connected) {
        const auto& state = rt_.state();
        if (r.tls && !(state.timeValid && state.tlsClockTrusted)) return Code::kTls;
        const auto code = r.wire.connect(r.host, r.port, r.tls, state.utcSeconds);
        if (code != Code::kOk) return code;
        r.connected = true;
        return Code::kBusy;
    }
    // The outgoing request is no longer needed when the receive phase begins.
    auto* bytes = reinterpret_cast<uint8_t*>(r.message);
    if (r.sent < r.length) {
        const int n = r.wire.send(bytes + r.sent, r.length - r.sent);
        if (n < 0 || n > r.length - r.sent) return n == -3 ? Code::kTls : Code::kIo;
        r.sent += n;
        return Code::kBusy;
    }
    const int n = r.wire.receive(bytes, sizeof(r.message));
    if (n == -1) return r.response.eof();
    if (n < 0 || size_t(n) > sizeof(r.message)) return n == -3 ? Code::kTls : Code::kIo;
    return n ? r.response.feed(bytes, n) : Code::kBusy;
}

void DeviceInkappGet::tick(uint32_t now) {
    if (!request_ || request_->finished) return;
    auto& r = *request_;
    if (static_cast<int32_t>(now - r.deadline) >= 0) r.result = Code::kTimeout;
    else if (!station_.active()) {
        const auto code = station_.begin();
        if (code == Code::kOk) return;
        // kBusy here is a terminal ownership conflict, not transport progress.
        r.result = code;
        r.finished = true;
    } else r.result = advance(r);
    if (r.result != Code::kBusy || r.finished) {
        r.finished = true;
        r.wire.stop();
        station_.stop();
    }
}

bool DeviceInkappGet::poll(Code& code, uint16_t& status, uint32_t& received) {
    if (request_ && !request_->finished) return false;
    code = request_ ? request_->result : Code::kCancelled;
    status = code == Code::kOk ? request_->response.status() : 0;
    received = code == Code::kOk ? request_->response.size() : 0;
    return true;
}

void DeviceInkappGet::stop() {
    if (!request_) return;
    request_->wire.stop();
    station_.stop();
    delete request_;
    request_ = nullptr;
}

}  // namespace net
#endif
