#pragma once

#include <cstddef>
#include <cstdint>
#include "config_generated.h"
#include "weather_cache.h"

namespace services {

enum class WeatherSyncState : uint8_t {
    kIdle = 0,
    kSyncing = 1,
    kOk = 2,
    kError = 3,
};

enum class WeatherSyncError : uint8_t {
    kNone = 0,
    kDisabled = 1,
    kMissingConfig = 2,
    kHttpsUnsupported = 3,
    kNoWifiCreds = 4,
    kWifiTimeout = 5,
    kHttpConnect = 6,
    kHttpStatus = 7,
    kHttpTimeout = 8,
    kResponseTooLarge = 9,
    kParseFailed = 10,
    kStorageFailed = 11,
    kCanceled = 12,
};

// Zero-initialized runtime sync status so static AppRuntime stays in .bss.
struct WeatherSyncStatus {
    WeatherSyncState state = WeatherSyncState::kIdle;
    WeatherSyncError error = WeatherSyncError::kNone;
    uint8_t consecutiveFailures = 0u;
    uint64_t lastAttemptUtcSec = 0u;
    uint64_t lastSuccessUtcSec = 0u;
};

struct HttpRequestSpec {
    char host[64]{};
    uint16_t port = 0u;  // Zero-initialized to prevent GCC emitting a 258 B .rodata template in DRAM.
    char path[192]{};
};

const char* weatherSyncStateTag(WeatherSyncState state);
const char* weatherSyncErrorTag(WeatherSyncError error);
uint8_t weatherProviderStepCount(WeatherProvider provider);

// Exponential backoff for automatic retries: 1st fail -> 5 min, 2nd -> 15 min, >=3rd -> 60 min
// (capped by configured intervalMinutes when intervalMinutes < 60).
uint32_t weatherSyncRetryDelayMs(uint16_t intervalMinutes, uint8_t consecutiveFailures);

// Percent-encodes UTF-8 query parameter bytes into dst[dstCap]. Returns false on truncation.
bool urlEncodePercent(const char* src, char* dst, size_t dstCap);

// Builds pure-HTTP request parameters for step 0..(stepCount-1).
bool buildWeatherRequest(WeatherProvider provider, const char* location, const char* apiKey,
                         uint8_t step, HttpRequestSpec& out, WeatherSyncError& err);

WeatherCondCode mapSeniverseCode(int code);
WeatherCondCode mapXiaomiCode(int code);
const char* xiaomiConditionText(int code, char* out, size_t cap);
uint8_t beaufortFromKmhTenths(int kmhTenths);
WeatherCondCode mapChineseWeatherText(const char* utf8Text);

// Zero-heap streaming JSON filter for Xiaomi Weather (/wtr-v3/weather/all).
// Responses are ~14-20 KB; this discards unused branches (forecastHourly, alerts,
// preHour, aqi, sourceMaps, etc.) on the fly using ~160 B of state and no body buffer.
class XiaomiWeatherFilter {
public:
    static constexpr size_t kMaxStreamBytes = 65536u;

    void reset(const char* location = nullptr);
    // Returns false immediately on syntax error, invalid depth, or oversized stream.
    bool feed(char ch);
    bool feed(const char* data, size_t len);
    // Finalizes parsed fields into inout. Returns false if required data is missing or JSON incomplete.
    bool finish(WeatherSnapshot& inout);
    size_t bytesRead() const { return bytesRead_; }

private:
    enum class State : uint8_t {
        kValueStart = 0,
        kInKey = 1,
        kAfterKey = 2,
        kInString = 3,
        kInScalar = 4,
        kAfterValue = 5,
    };
    enum class Node : uint8_t {
        kIgnore = 0,
        kRoot = 1,
        kCurrent = 2,
        kCurTemp = 3,
        kCurHumi = 4,
        kCurWind = 5,
        kCurWindSpeed = 6,
        kDaily = 7,
        kDailyTemp = 8,
        kDailyTempArr = 9,
        kDailyTempItem = 10,
        kDailyWeather = 11,
        kDailyWeatherArr = 12,
        kDailyWeatherItem = 13,
        kDailyPop = 14,
        kDailyPopArr = 15,
    };
    static constexpr uint8_t kMaxDepth = 16u;

    bool beginContainer(bool isArray);
    bool endContainer(bool isArray);
    bool closeValue();
    void applyLeaf(const char* text);
    bool isTrackedLeaf() const;
    Node childNodeForKey(Node parent, const char* key) const;
    bool advanceArrayItem();

    State state_ = State::kValueStart;
    uint8_t depth_ = 0u;
    uint8_t arrDepthMask_[2]{};
    Node nodes_[kMaxDepth]{};
    uint8_t arrIdx_[3]{};  // index for daily temp, weather, pop arrays
    char key_[28]{};
    uint8_t keyLen_ = 0u;
    char val_[20]{};
    uint8_t valLen_ = 0u;
    bool inEscape_ = false;
    uint8_t unicodeSkip_ = 0u;
    bool expectingKey_ = false;
    bool failed_ = false;
    size_t bytesRead_ = 0u;

    // Extracted compact fields
    char city_[24]{};
    int16_t curTempTenths_ = WeatherSnapshot::kTempUnset;
    uint8_t curHumiPct_ = WeatherSnapshot::kMetricUnknown;
    int16_t curWeatherCode_ = -1;
    uint8_t curWindScale_ = WeatherSnapshot::kMetricUnknown;
    bool hasCurTemp_ = false;
    bool hasCurWeather_ = false;
    int16_t dayFromTemp_[3]{WeatherSnapshot::kTempUnset, WeatherSnapshot::kTempUnset, WeatherSnapshot::kTempUnset};
    int16_t dayToTemp_[3]{WeatherSnapshot::kTempUnset, WeatherSnapshot::kTempUnset, WeatherSnapshot::kTempUnset};
    int16_t dayFromCode_[3]{-1, -1, -1};
    int8_t dayPop_[3]{-1, -1, -1};
};

struct XiaomiCity {
    char name[32]{};
    char affiliation[48]{};
    char locationKey[32]{};
};

// Zero-heap streaming JSON filter for Xiaomi Weather city search / hots array.
// Stops capturing after kMaxCities items while safely draining the remaining JSON.
class XiaomiCityFilter {
public:
    static constexpr uint8_t kMaxCities = 6u;
    static constexpr size_t kMaxStreamBytes = 16384u;

    void reset();
    bool feed(char ch);
    bool feed(const char* data, size_t len);
    bool full() const { return count_ >= kMaxCities; }
    uint8_t count() const { return count_; }
    const XiaomiCity& at(uint8_t idx) const { return cities_[idx]; }

private:
    enum class State : uint8_t {
        kValueStart = 0,
        kInKey = 1,
        kAfterKey = 2,
        kInString = 3,
        kInScalar = 4,
        kAfterValue = 5,
    };

    State state_ = State::kValueStart;
    uint8_t depth_ = 0u;
    uint8_t arrDepthMask_ = 0u;
    bool expectingKey_ = false;
    bool inEscape_ = false;
    bool failed_ = false;
    uint8_t unicodeSkip_ = 0u;
    char key_[20]{};
    uint8_t keyLen_ = 0u;
    char val_[48]{};
    uint8_t valLen_ = 0u;
    size_t bytesRead_ = 0u;
    uint8_t count_ = 0u;
    XiaomiCity cur_{};
    XiaomiCity cities_[kMaxCities]{};
};

// Zero-heap parsers for supported pure-HTTP providers (ADR-0029).
// Multi-step providers accumulate into a staged WeatherSnapshot and only commit atomically
// after finalizeSyncedWeather() succeeds.
bool parseSeniverseNow(const char* json, WeatherSnapshot& inout);
bool parseSeniverseDaily(const char* json, WeatherSnapshot& inout);
bool parseAmapLive(const char* json, WeatherSnapshot& inout);
bool parseAmapForecast(const char* json, WeatherSnapshot& inout);
bool parseCustomHttpWeather(const char* json, uint64_t utcSec, WeatherSnapshot& out);

bool finalizeSyncedWeather(WeatherSnapshot& snap, uint64_t utcSec);

}  // namespace services
