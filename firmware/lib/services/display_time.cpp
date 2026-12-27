#include "display_time.h"

namespace services {

int16_t displayOffset(const Config& cfg, telemetry::DateTime utc) {
    switch (static_cast<TimeRegion>(cfg.timeRegion)) {
        case TimeRegion::kShanghai: return 480;
        case TimeRegion::kBerlin: {
            if (!utc.valid()) return 60;
            // EU transitions at 01:00 UTC on the last Sundays of March and October.
            auto after = [&](uint8_t month) {
                if (utc.month != month) return utc.month > month;
                const uint8_t sunday = 31 - telemetry::DateTime{utc.year, month, 31}.weekday();
                return utc.day > sunday || (utc.day == sunday && utc.hour >= 1);
            };
            return after(3) && !after(10) ? 120 : 60;
        }
        default: return cfg.utcOffsetMinutes;
    }
}

telemetry::DateTime localTime(const Config& cfg, uint64_t utcSeconds) {
    const auto utc = telemetry::DateTime::fromSeconds(utcSeconds);
    return telemetry::shifted(utc, displayOffset(cfg, utc));
}

uint64_t localToUtcSeconds(const Config& cfg, telemetry::DateTime local) {
    if (!local.valid()) return 0ULL;
    const int16_t initialOffset = displayOffset(cfg, local);
    telemetry::DateTime utc = telemetry::shifted(local, -initialOffset);
    if (!utc.valid()) return 0ULL;
    const int16_t refinedOffset = displayOffset(cfg, utc);
    if (refinedOffset != initialOffset) {
        utc = telemetry::shifted(local, -refinedOffset);
        if (!utc.valid()) return 0ULL;
    }
    return utc.seconds();
}

void formatTime(const Config& cfg, uint64_t utcSeconds, char (&out)[9]) {
    const auto dt = localTime(cfg, utcSeconds);
    const unsigned hour = cfg.clock12HourEnabled ? (dt.hour + 11u) % 12u + 1u : dt.hour;
    out[0] = '0' + hour / 10;
    out[1] = '0' + hour % 10;
    out[2] = ':';
    out[3] = '0' + dt.minute / 10;
    out[4] = '0' + dt.minute % 10;
    out[5] = cfg.clock12HourEnabled ? ' ' : '\0';
    out[6] = cfg.clock12HourEnabled ? (dt.hour >= 12 ? 'P' : 'A') : '\0';
    out[7] = cfg.clock12HourEnabled ? 'M' : '\0';
    out[8] = '\0';
}

}  // namespace services
