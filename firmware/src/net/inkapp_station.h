#pragma once

#include <cstdint>

#include "inkapp_host_generated.h"

namespace runtime {
class AppRuntime;
}

namespace net {

// Short-lived INKAPP STA link. The caller serializes it with RSS and session exit.
class InkappStation {
public:
    explicit InkappStation(runtime::AppRuntime& rt);

    // kOk: request accepted (or borrowing an already-connected STA); kBusy: radio owner busy.
    // Non-blocking; poll() reports kBusy until connected and kOk while the link is up.
    runtime::inkapp::Code begin();
    // On kOffline the owner must stop its wire before releasing the radio with stop().
    runtime::inkapp::Code poll();
    void stop();
    bool active() const;

private:
    runtime::AppRuntime& rt_;
    uint32_t deadlineMs_ = 0u;
    bool active_ = false;
    bool ownsRadio_ = false;
    bool connected_ = false;
};

}  // namespace net
