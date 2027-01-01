#pragma once

#include "inkapp_host_generated.h"
#include <cstddef>

namespace net {

// One platform connection. Only the foreground loop calls these methods.
// No callback may retain a request, response, or pointer into WorkArena.
class InkappWire {
public:
    InkappWire() = default;
    ~InkappWire() { stop(); }
    InkappWire(const InkappWire&) = delete;
    InkappWire& operator=(const InkappWire&) = delete;
    // kBusy: DNS, TCP or handshake in progress. host lives until stop().
    runtime::inkapp::Code connect(const char* host, uint16_t port, bool tls, uint64_t unixSeconds);
    // Positive byte count, 0 pending, -1 clean EOF, -2 I/O error, -3 TLS error.
    int send(const uint8_t* data, size_t n);
    int receive(uint8_t* data, size_t capacity);
    void stop();

private:
    struct State;
    State* state_ = nullptr;
};

}  // namespace net
