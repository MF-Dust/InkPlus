#pragma once

#include "inkapp_host.h"
#include "net/inkapp_station.h"

namespace net {

// AppRuntime owns the grant. Only the top-level loop advances DNS, TCP and TLS;
// interpreter callbacks only submit, collect or cancel the one outstanding GET.
class DeviceInkappGet final : public runtime::inkapp::IHttpGet {
public:
    using Code = runtime::inkapp::Code;
    DeviceInkappGet(runtime::AppRuntime& rt, const char* allowedOrigin)
        : IHttpGet(allowedOrigin), rt_(rt), station_(rt) {}
    ~DeviceInkappGet() override { stop(); }
    DeviceInkappGet(const DeviceInkappGet&) = delete;
    DeviceInkappGet& operator=(const DeviceInkappGet&) = delete;
    Code begin(runtime::inkapp::Text url, uint32_t timeoutMs, uint8_t* dst, uint32_t capacity) override;
    bool poll(Code& code, uint16_t& status, uint32_t& received) override;
    void stop() override;
    void tick(uint32_t now);
    bool active() const { return request_ != nullptr; }

private:
    struct Request;
    Code advance(Request& r);
    runtime::AppRuntime& rt_;
    InkappStation station_;
    Request* request_ = nullptr;
};

}  // namespace net
