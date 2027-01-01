#pragma once

#include "config_generated.h"
#include "types.h"

namespace runtime {

// Narrow AppRuntime double for the station and device GET coordinator.
class AppRuntime {
public:
    struct State {
        core::BoardCaps boardCaps = core::kCapWifi;
        bool timeValid = false, tlsClockTrusted = false;
        uint64_t utcSeconds = 0;
        uint32_t nowMs = 0;
    };

    explicit AppRuntime(core::BoardCaps caps = core::kCapWifi) { state_.boardCaps = caps; }

    services::Config& config() { return config_; }
    const services::Config& config() const { return config_; }
    const State& state() const { return state_; }
    State& mutableState() { return state_; }

private:
    services::Config config_{};
    State state_{};
};

}  // namespace runtime
