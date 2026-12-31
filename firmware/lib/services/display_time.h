#pragma once

#include "config_generated.h"
#include "telemetry.h"

namespace services {

int16_t displayOffset(const Config& cfg, telemetry::DateTime utc);
telemetry::DateTime localTime(const Config& cfg, uint64_t utcSeconds);
uint64_t localToUtcSeconds(const Config& cfg, telemetry::DateTime local);
void formatTime(const Config& cfg, uint64_t utcSeconds, char (&out)[9]);

}  // namespace services
