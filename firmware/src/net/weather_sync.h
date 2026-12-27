#pragma once

#include <cstdint>

namespace runtime {
class AppRuntime;
}

namespace net {

// Time and weather share a short-lived STA connection (ADR-0039).
// Runs outside WorkArena and TransferMode: powers Wi-Fi STA on only for the sync window and
// powers it off immediately after completion, or reuses an already-connected TransferMode STA.
void requestTimeSync(bool manual);
void requestWeatherSync(bool manual);
void tickWeatherSync(runtime::AppRuntime& rt, uint32_t nowMs);
void abortWeatherSync(runtime::AppRuntime& rt);
bool weatherSyncActive();

}  // namespace net
