#pragma once

#include <cstdint>

namespace runtime { class AppRuntime; }

namespace net {

// The owner keeps STA connected through completion or cancellation.
class TimeSync {
public:
    void start(const char* server, uint32_t nowMs);
    void tick(runtime::AppRuntime& rt, uint32_t nowMs, bool notify);
    void stop();
    bool pending() const { return pending_; }

private:
    uint32_t started_ = 0;
    bool pending_ = false;
};

}  // namespace net
