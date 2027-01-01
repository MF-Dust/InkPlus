#if defined(NATIVE_SIM) && defined(INKSLIP_INKAPP_GET)
#include "net/sim_inkapp_get.h"

#include <cstring>
#include <string_view>
#if defined(_WIN32)
#include <winsock2.h>
#else
#include <arpa/inet.h>
#include <sys/socket.h>
#endif

namespace net {
namespace {

// Validate the address curl is actually about to connect to, not a prior DNS lookup.
bool publicV4(uint32_t ip) {
    const unsigned a = ip >> 24, b = (ip >> 16) & 255, c = (ip >> 8) & 255;
    return a && a != 10 && a != 127 && a < 224 &&
           !(a == 100 && b >= 64 && b <= 127) && !(a == 169 && b == 254) &&
           !(a == 172 && b >= 16 && b <= 31) &&
           !(a == 192 && (b == 168 || (b == 0 && (c == 0 || c == 2)) || (b == 88 && c == 99))) &&
           !(a == 198 && (b == 18 || b == 19 || (b == 51 && c == 100))) &&
           !(a == 203 && b == 0 && c == 113);
}

bool equalAscii(std::string_view s, std::string_view lower) {
    if (s.size() != lower.size()) return false;
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if ((c >= 'A' && c <= 'Z' ? c + 32 : c) != lower[i]) return false;
    }
    return true;
}

}  // namespace

SimInkappGet::SimInkappGet(const char* origin) : IHttpGet(origin) {
    initialized_ = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
}

SimInkappGet::~SimInkappGet() {
    stop();
    if (initialized_) curl_global_cleanup();
}

bool SimInkappGet::available() const {
    // The exact, validated manifest origin must also fit the permission sheet.
    if (!initialized_ || !origin || std::strlen(origin) > 22 ||
        (std::strncmp(origin, "https://", 8) && std::strncmp(origin, "http://", 7))) return false;
    const auto* version = curl_version_info(CURLVERSION_NOW);
    return version && (version->features & CURL_VERSION_ASYNCHDNS) && (version->features & CURL_VERSION_SSL);
}

curl_socket_t SimInkappGet::openSocket(void* owner, curlsocktype purpose, curl_sockaddr* address) {
    auto& self = *static_cast<SimInkappGet*>(owner);
    if (self.failure_ != Code::kOk || purpose != CURLSOCKTYPE_IPCXN || address->family != AF_INET ||
        address->addrlen != sizeof(sockaddr_in) ||
        !publicV4(ntohl(reinterpret_cast<const sockaddr_in*>(&address->addr)->sin_addr.s_addr))) {
        self.failure_ = Code::kDenied;
        return CURL_SOCKET_BAD;
    }
    return ::socket(address->family, address->socktype, address->protocol);
}

size_t SimInkappGet::body(char* ptr, size_t size, size_t count, void* owner) {
    auto& self = *static_cast<SimInkappGet*>(owner);
    const size_t n = size * count;
    if (n > self.capacity_ - self.received_) {
        self.failure_ = Code::kQuota;
        return 0;
    }
    if (n) std::memcpy(self.dst_ + self.received_, ptr, n);
    self.received_ += n;
    return n;
}

size_t SimInkappGet::header(char* ptr, size_t size, size_t count, void* owner) {
    auto& self = *static_cast<SimInkappGet*>(owner);
    const size_t n = size * count;
    if (n > 8192 - self.headerBytes_) {
        self.failure_ = Code::kQuota;
        return 0;
    }
    self.headerBytes_ += n;
    std::string_view line(ptr, n);
    const auto colon = line.find(':');
    if (colon != line.npos && equalAscii(line.substr(0, colon), "content-encoding")) {
        line.remove_prefix(colon + 1);
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
        while (!line.empty() && std::strchr(" \t\r\n", line.back())) line.remove_suffix(1);
        if (!equalAscii(line, "identity")) {
            self.failure_ = Code::kUnsupported;
            return 0;
        }
    }
    return n;
}

SimInkappGet::Code SimInkappGet::begin(runtime::inkapp::Text url, uint32_t timeoutMs,
                                        uint8_t* dst, uint32_t capacity) {
    if (multi_) return Code::kBusy;
    if (!available()) return Code::kUnsupported;
    if (!url.data || !url.size || url.size >= vfs::MountTable::kMaxPathLen || !timeoutMs || !dst) return Code::kInvalid;
    char address[vfs::MountTable::kMaxPathLen];
    std::memcpy(address, url.data, url.size);
    address[url.size] = 0;
    dst_ = dst;
    capacity_ = capacity;
    headerBytes_ = received_ = 0;
    failure_ = Code::kOk;
    multi_ = curl_multi_init();
    easy_ = curl_easy_init();
    if (!multi_ || !easy_ || curl_easy_setopt(easy_, CURLOPT_URL, address) ||
        curl_easy_setopt(easy_, CURLOPT_PROTOCOLS_STR, "http,https") ||
        curl_easy_setopt(easy_, CURLOPT_PROXY, "") || curl_easy_setopt(easy_, CURLOPT_FOLLOWLOCATION, 0L) ||
        curl_easy_setopt(easy_, CURLOPT_IPRESOLVE, long(CURL_IPRESOLVE_V4)) ||
        curl_easy_setopt(easy_, CURLOPT_OPENSOCKETFUNCTION, openSocket) ||
        curl_easy_setopt(easy_, CURLOPT_OPENSOCKETDATA, this) ||
        curl_easy_setopt(easy_, CURLOPT_SSL_VERIFYPEER, 1L) || curl_easy_setopt(easy_, CURLOPT_SSL_VERIFYHOST, 2L) ||
        curl_easy_setopt(easy_, CURLOPT_NOSIGNAL, 1L) || curl_easy_setopt(easy_, CURLOPT_TIMEOUT_MS, long(timeoutMs)) ||
        curl_easy_setopt(easy_, CURLOPT_ACCEPT_ENCODING, "identity") ||
        curl_easy_setopt(easy_, CURLOPT_HTTP_CONTENT_DECODING, 0L) ||
        curl_easy_setopt(easy_, CURLOPT_WRITEFUNCTION, body) || curl_easy_setopt(easy_, CURLOPT_WRITEDATA, this) ||
        curl_easy_setopt(easy_, CURLOPT_HEADERFUNCTION, header) || curl_easy_setopt(easy_, CURLOPT_HEADERDATA, this) ||
        curl_multi_add_handle(multi_, easy_) != CURLM_OK) {
        stop();
        return Code::kIo;
    }
    return Code::kOk;
}

bool SimInkappGet::poll(Code& code, uint16_t& status, uint32_t& received) {
    int active = 0;
    code = Code::kIo;
    if (!multi_ || curl_multi_perform(multi_, &active) != CURLM_OK) return true;
    if (active) return false;
    int remaining = 0;
    const auto* result = curl_multi_info_read(multi_, &remaining);
    if (failure_ != Code::kOk) code = failure_;
    else if (result && result->msg == CURLMSG_DONE) {
        switch (result->data.result) {
            case CURLE_OK: {
                long value = 0;
                if (!curl_easy_getinfo(easy_, CURLINFO_RESPONSE_CODE, &value) && value >= 100 && value <= 599) {
                    status = value;
                    received = received_;
                    code = Code::kOk;
                }
                break;
            }
            case CURLE_COULDNT_RESOLVE_HOST: case CURLE_COULDNT_CONNECT: code = Code::kOffline; break;
            case CURLE_OPERATION_TIMEDOUT: code = Code::kTimeout; break;
            case CURLE_SSL_CONNECT_ERROR: case CURLE_PEER_FAILED_VERIFICATION:
            case CURLE_SSL_CACERT_BADFILE: code = Code::kTls; break;
            default: break;
        }
    }
    return true;
}

void SimInkappGet::stop() {
    if (multi_ && easy_) curl_multi_remove_handle(multi_, easy_);
    if (easy_) curl_easy_cleanup(easy_);
    if (multi_) curl_multi_cleanup(multi_);
    easy_ = nullptr;
    multi_ = nullptr;
    dst_ = nullptr;
}

}  // namespace net
#endif
