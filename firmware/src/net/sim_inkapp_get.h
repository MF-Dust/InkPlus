#pragma once

#include "inkapp_host.h"
#include <curl/curl.h>

namespace net {

// One easy handle per request. Neither cookies nor connection state cross runs.
class SimInkappGet final : public runtime::inkapp::IHttpGet {
public:
    using Code = runtime::inkapp::Code;
    explicit SimInkappGet(const char* origin);
    ~SimInkappGet() override;
    SimInkappGet(const SimInkappGet&) = delete;
    SimInkappGet& operator=(const SimInkappGet&) = delete;
    bool available() const;
    Code begin(runtime::inkapp::Text url, uint32_t timeoutMs, uint8_t* dst, uint32_t capacity) override;
    bool poll(Code& code, uint16_t& status, uint32_t& received) override;
    void stop() override;

private:
    static curl_socket_t openSocket(void*, curlsocktype, curl_sockaddr*);
    static size_t body(char*, size_t, size_t, void*);
    static size_t header(char*, size_t, size_t, void*);
    CURLM* multi_ = nullptr;
    CURL* easy_ = nullptr;
    uint8_t* dst_ = nullptr;
    uint32_t capacity_ = 0, received_ = 0, headerBytes_ = 0;
    Code failure_ = Code::kOk;
    bool initialized_ = false;
};

}  // namespace net
