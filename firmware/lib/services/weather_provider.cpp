#include "weather_provider.h"

#include <cstdlib>
#include <cstring>
#include "api_codecs.h"
#include "progmem.h"

namespace services {

namespace {

constexpr uint8_t kMaxJsonDepth = 8u;

// Deduplicated PROGMEM string literals reused across weather_provider.cpp.
static const char kKeyValue[] INKSLIP_PROGMEM = "value";
static const char kKeyTemperature[] INKSLIP_PROGMEM = "temperature";
static const char kKeyHumidity[] INKSLIP_PROGMEM = "humidity";
static const char kKeyWeather[] INKSLIP_PROGMEM = "weather";
static const char kKeyFrom[] INKSLIP_PROGMEM = "from";
static const char kKeyTo[] INKSLIP_PROGMEM = "to";
static const char kKeyWindScale[] INKSLIP_PROGMEM = "wind_scale";
static const char kKeyName[] INKSLIP_PROGMEM = "name";
static const char kKeyResults[] INKSLIP_PROGMEM = "results";
static const char kKeyPop[] INKSLIP_PROGMEM = "pop";
static const char kKeyStatus[] INKSLIP_PROGMEM = "status";
static const char kKeyNull[] INKSLIP_PROGMEM = "null";
static const char kKeyIdle[] INKSLIP_PROGMEM = "idle";
static const char kKeyError[] INKSLIP_PROGMEM = "error";

bool isUnreservedUrlChar(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
           c == '-' || c == '_' || c == '.' || c == '~' || c == ':' || c == ',';
}

char hexDigit(uint8_t v) { return static_cast<char>(v < 10u ? ('0' + v) : ('A' + (v - 10u))); }

bool appendStr(char* dst, size_t cap, size_t& pos, const char* s) {
    if (!s) return true;
    while (*s) {
        if (pos + 1u >= cap) return false;
        dst[pos++] = *s++;
    }
    dst[pos] = '\0';
    return true;
}

bool appendPgm(char* dst, size_t cap, size_t& pos, const char* pgmStr) {
    if (!pgmStr) return true;
    for (;;) {
        const char c = static_cast<char>(INKSLIP_PGM_READ_U8(pgmStr++));
        if (c == '\0') break;
        if (pos + 1u >= cap) return false;
        dst[pos++] = c;
    }
    dst[pos] = '\0';
    return true;
}

bool appendEncoded(char* dst, size_t cap, size_t& pos, const char* s) {
    if (!s) return true;
    char tmp[128];
    if (!urlEncodePercent(s, tmp, sizeof(tmp))) return false;
    return appendStr(dst, cap, pos, tmp);
}

bool startsWithNoCasePgm(const char* s, const char* pgmPrefix) {
    if (!s || !pgmPrefix) return false;
    for (;;) {
        unsigned char b = INKSLIP_PGM_READ_U8(pgmPrefix++);
        if (b == 0u) return true;
        unsigned char a = static_cast<unsigned char>(*s++);
        if (a >= 'A' && a <= 'Z') a = static_cast<unsigned char>(a + ('a' - 'A'));
        if (b >= 'A' && b <= 'Z') b = static_cast<unsigned char>(b + ('a' - 'A'));
        if (a != b) return false;
    }
}

void copyTruncUtf8(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0u) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t i = 0u;
    while (src[i] != '\0' && i + 1u < cap) {
        const unsigned char c = static_cast<unsigned char>(src[i]);
        size_t len = 1u;
        if ((c & 0xE0u) == 0xC0u) len = 2u;
        else if ((c & 0xF0u) == 0xE0u) len = 3u;
        else if ((c & 0xF8u) == 0xF0u) len = 4u;
        if (i + len >= cap) break;
        for (size_t k = 0u; k < len && src[i + k] != '\0'; ++k) {
            dst[i + k] = src[i + k];
        }
        i += len;
    }
    dst[i] = '\0';
}

bool parseIntRange(const char* s, int minVal, int maxVal, int& out) {
    if (!s || *s == '\0') return false;
    while (*s == ' ' || *s == '\t') ++s;
    bool neg = false;
    if (*s == '-') {
        neg = true;
        ++s;
    } else if (*s == '+') {
        ++s;
    }
    if (*s < '0' || *s > '9') return false;
    int val = 0;
    while (*s >= '0' && *s <= '9') {
        val = val * 10 + (*s - '0');
        if (val > 100000) return false;
        ++s;
    }
    if (*s == '.') {
        ++s;
        if (*s >= '5' && *s <= '9') ++val;
        while (*s >= '0' && *s <= '9') ++s;
    }
    while (*s == ' ' || *s == '\t') ++s;
    if (*s != '\0') return false;
    if (neg) val = -val;
    if (val < minVal || val > maxVal) return false;
    out = val;
    return true;
}

class FlexJson {
public:
    explicit FlexJson(const char* src) : p_(src ? src : "") {}

    void skipWs() {
        while (*p_ == ' ' || *p_ == '\t' || *p_ == '\r' || *p_ == '\n') ++p_;
    }

    char peek() {
        skipWs();
        return *p_;
    }

    bool consume(char ch) {
        skipWs();
        if (*p_ != ch) return false;
        ++p_;
        return true;
    }

    bool readString(char* dst, size_t cap) {
        skipWs();
        if (*p_ != '"') return false;
        ++p_;
        size_t n = 0u;
        auto pushByte = [&](char b) {
            if (dst && cap > 0u && n + 1u < cap) dst[n++] = b;
        };
        while (*p_ != '"') {
            unsigned char c = static_cast<unsigned char>(*p_);
            if (c == '\0' || c < 0x20u) return false;
            if (c == '\\') {
                ++p_;
                const char esc = *p_;
                if (esc == '\0') return false;
                if (esc == 'u') {
                    uint32_t cp = 0u;
                    for (int i = 0; i < 4; ++i) {
                        ++p_;
                        const char h = *p_;
                        uint32_t d = 0u;
                        if (h >= '0' && h <= '9') d = static_cast<uint32_t>(h - '0');
                        else if (h >= 'a' && h <= 'f') d = 10u + static_cast<uint32_t>(h - 'a');
                        else if (h >= 'A' && h <= 'F') d = 10u + static_cast<uint32_t>(h - 'A');
                        else return false;
                        cp = (cp << 4u) | d;
                    }
                    if (cp < 0x80u) {
                        pushByte(static_cast<char>(cp));
                    } else if (cp < 0x800u) {
                        if (!dst || cap == 0u || n + 2u < cap) {
                            pushByte(static_cast<char>(0xC0u | (cp >> 6u)));
                            pushByte(static_cast<char>(0x80u | (cp & 0x3Fu)));
                        }
                    } else {
                        if (!dst || cap == 0u || n + 3u < cap) {
                            pushByte(static_cast<char>(0xE0u | (cp >> 12u)));
                            pushByte(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
                            pushByte(static_cast<char>(0x80u | (cp & 0x3Fu)));
                        }
                    }
                    ++p_;
                    continue;
                }
                switch (esc) {
                    case '"': pushByte('"'); break;
                    case '\\': pushByte('\\'); break;
                    case '/': pushByte('/'); break;
                    case 'n': pushByte('\n'); break;
                    case 'r': pushByte('\r'); break;
                    case 't': pushByte('\t'); break;
                    case 'b': pushByte('\b'); break;
                    case 'f': pushByte('\f'); break;
                    default: return false;
                }
                ++p_;
                continue;
            }
            pushByte(static_cast<char>(c));
            ++p_;
        }
        ++p_;
        if (dst && cap > 0u) dst[n] = '\0';
        return true;
    }

    bool readScalarText(char* dst, size_t cap) {
        const char ch = peek();
        if (ch == '"') return readString(dst, cap);
        if (ch == '-' || (ch >= '0' && ch <= '9')) {
            size_t n = 0u;
            while (*p_ == '-' || *p_ == '+' || *p_ == '.' || *p_ == 'e' || *p_ == 'E' ||
                   (*p_ >= '0' && *p_ <= '9')) {
                if (dst && cap > 0u && n + 1u < cap) dst[n++] = *p_;
                ++p_;
            }
            if (dst && cap > 0u) dst[n] = '\0';
            return n > 0u;
        }
        return false;
    }

    bool readOptionalScalarText(char* dst, size_t cap, bool& isNull) {
        isNull = false;
        skipWs();
        if (startsWithNoCasePgm(p_, kKeyNull)) {
            const char after = p_[4];
            if (after == '\0' || after == ',' || after == '}' || after == ']' ||
                after == ' ' || after == '\t' || after == '\r' || after == '\n') {
                p_ += 4;
                if (dst && cap > 0u) dst[0] = '\0';
                isNull = true;
                return true;
            }
        }
        return readScalarText(dst, cap);
    }

    bool skipValue(uint8_t depth = 0u) {
        if (depth >= kMaxJsonDepth) return false;
        const char ch = peek();
        if (ch == '"') return readString(nullptr, 0u);
        if (ch == '{') {
            ++p_;
            if (peek() == '}') {
                ++p_;
                return true;
            }
            for (;;) {
                if (!readString(nullptr, 0u)) return false;
                if (!consume(':')) return false;
                if (!skipValue(static_cast<uint8_t>(depth + 1u))) return false;
                if (peek() == ',') {
                    ++p_;
                    continue;
                }
                return consume('}');
            }
        }
        if (ch == '[') {
            ++p_;
            if (peek() == ']') {
                ++p_;
                return true;
            }
            for (;;) {
                if (!skipValue(static_cast<uint8_t>(depth + 1u))) return false;
                if (peek() == ',') {
                    ++p_;
                    continue;
                }
                return consume(']');
            }
        }
        if (startsWithNoCasePgm(p_, INKSLIP_PSTR("true"))) {
            p_ += 4;
            return true;
        }
        if (startsWithNoCasePgm(p_, INKSLIP_PSTR("false"))) {
            p_ += 5;
            return true;
        }
        if (startsWithNoCasePgm(p_, kKeyNull)) {
            p_ += 4;
            return true;
        }
        if (ch == '-' || (ch >= '0' && ch <= '9')) {
            while (*p_ == '-' || *p_ == '+' || *p_ == '.' || *p_ == 'e' || *p_ == 'E' ||
                   (*p_ >= '0' && *p_ <= '9')) {
                ++p_;
            }
            return true;
        }
        return false;
    }

    using ObjFn = bool (*)(const char* key, FlexJson& c, void* user);
    using ArrFn = bool (*)(uint8_t idx, FlexJson& c, void* user);

    bool forEachObject(ObjFn fn, void* user) {
        if (!consume('{')) return false;
        if (peek() == '}') {
            ++p_;
            return true;
        }
        char key[32];
        for (;;) {
            if (!readString(key, sizeof(key))) return false;
            if (!consume(':')) return false;
            if (!fn(key, *this, user)) return false;
            if (peek() == ',') {
                ++p_;
                continue;
            }
            return consume('}');
        }
    }

    bool forEachArray(ArrFn fn, void* user) {
        if (!consume('[')) return false;
        if (peek() == ']') {
            ++p_;
            return true;
        }
        uint8_t idx = 0u;
        for (;;) {
            if (!fn(idx++, *this, user)) return false;
            if (peek() == ',') {
                ++p_;
                continue;
            }
            return consume(']');
        }
    }

private:
    const char* p_ = "";
};

bool hasSubstrPgm(const char* haystack, const char* pgmNeedle) {
    return haystack && pgmNeedle && INKSLIP_PGM_STRSTR(haystack, pgmNeedle) != nullptr;
}

const char* copyTagFromPgm(const char* pgmStr) {
    static char tagBuf[20]{};  // .bss, 20 B total instead of ~200 B in ESP8266 .rodata DRAM
    INKSLIP_PGM_STRNCPY(tagBuf, pgmStr, sizeof(tagBuf) - 1u);
    tagBuf[sizeof(tagBuf) - 1u] = '\0';
    return tagBuf;
}

}  // namespace

const char* weatherSyncStateTag(WeatherSyncState state) {
    switch (state) {
        case WeatherSyncState::kIdle: return copyTagFromPgm(kKeyIdle);
        case WeatherSyncState::kSyncing: return copyTagFromPgm(INKSLIP_PSTR("syncing"));
        case WeatherSyncState::kOk: return copyTagFromPgm(INKSLIP_PSTR("ok"));
        case WeatherSyncState::kError: return copyTagFromPgm(kKeyError);
    }
    return copyTagFromPgm(kKeyIdle);
}

const char* weatherSyncErrorTag(WeatherSyncError error) {
    switch (error) {
        case WeatherSyncError::kNone: return "";
        case WeatherSyncError::kDisabled: return copyTagFromPgm(INKSLIP_PSTR("disabled"));
        case WeatherSyncError::kMissingConfig: return copyTagFromPgm(INKSLIP_PSTR("missing_config"));
        case WeatherSyncError::kHttpsUnsupported: return copyTagFromPgm(INKSLIP_PSTR("https_unsupported"));
        case WeatherSyncError::kNoWifiCreds: return copyTagFromPgm(INKSLIP_PSTR("no_wifi"));
        case WeatherSyncError::kWifiTimeout: return copyTagFromPgm(INKSLIP_PSTR("wifi_timeout"));
        case WeatherSyncError::kHttpConnect: return copyTagFromPgm(INKSLIP_PSTR("http_connect"));
        case WeatherSyncError::kHttpStatus: return copyTagFromPgm(INKSLIP_PSTR("http_status"));
        case WeatherSyncError::kHttpTimeout: return copyTagFromPgm(INKSLIP_PSTR("http_timeout"));
        case WeatherSyncError::kResponseTooLarge: return copyTagFromPgm(INKSLIP_PSTR("response_too_large"));
        case WeatherSyncError::kParseFailed: return copyTagFromPgm(INKSLIP_PSTR("parse_failed"));
        case WeatherSyncError::kStorageFailed: return copyTagFromPgm(INKSLIP_PSTR("storage_failed"));
        case WeatherSyncError::kCanceled: return copyTagFromPgm(INKSLIP_PSTR("canceled"));
    }
    return copyTagFromPgm(kKeyError);
}

uint8_t weatherProviderStepCount(WeatherProvider provider) {
    return (provider == WeatherProvider::kCustomHttp || provider == WeatherProvider::kXiaomi) ? 1u : 2u;
}

uint32_t weatherSyncRetryDelayMs(uint16_t intervalMinutes, uint8_t consecutiveFailures) {
    const uint32_t normalMin = intervalMinutes < 30u ? 30u : static_cast<uint32_t>(intervalMinutes);
    if (consecutiveFailures == 0u) return normalMin * 60000u;
    uint32_t backoffMin = 60u;
    if (consecutiveFailures == 1u) backoffMin = 5u;
    else if (consecutiveFailures == 2u) backoffMin = 15u;
    if (backoffMin > normalMin) backoffMin = normalMin;
    return backoffMin * 60000u;
}

bool urlEncodePercent(const char* src, char* dst, size_t dstCap) {
    if (!dst || dstCap == 0u) return false;
    if (!src) {
        dst[0] = '\0';
        return true;
    }
    size_t pos = 0u;
    while (*src) {
        const unsigned char c = static_cast<unsigned char>(*src++);
        if (isUnreservedUrlChar(c)) {
            if (pos + 1u >= dstCap) return false;
            dst[pos++] = static_cast<char>(c);
        } else {
            if (pos + 3u >= dstCap) return false;
            dst[pos++] = '%';
            dst[pos++] = hexDigit(static_cast<uint8_t>(c >> 4u));
            dst[pos++] = hexDigit(static_cast<uint8_t>(c & 0x0Fu));
        }
    }
    dst[pos] = '\0';
    return true;
}

bool buildWeatherRequest(WeatherProvider provider, const char* location, const char* apiKey,
                         uint8_t step, HttpRequestSpec& out, WeatherSyncError& err) {
    out = HttpRequestSpec{};
    err = WeatherSyncError::kNone;
    if (step >= weatherProviderStepCount(provider)) {
        err = WeatherSyncError::kMissingConfig;
        return false;
    }
    if (!location || location[0] == '\0') {
        err = WeatherSyncError::kMissingConfig;
        return false;
    }

    if (provider == WeatherProvider::kCustomHttp) {
        if (startsWithNoCasePgm(location, INKSLIP_PSTR("https://"))) {
            err = WeatherSyncError::kHttpsUnsupported;
            return false;
        }
        if (!startsWithNoCasePgm(location, INKSLIP_PSTR("http://"))) {
            err = WeatherSyncError::kMissingConfig;
            return false;
        }
        const char* p = location + 7;
        if (*p == '\0' || *p == '/' || *p == ':') {
            err = WeatherSyncError::kMissingConfig;
            return false;
        }
        size_t hostLen = 0u;
        while (*p != '\0' && *p != '/' && *p != ':') {
            if (hostLen + 1u >= sizeof(out.host)) {
                err = WeatherSyncError::kMissingConfig;
                return false;
            }
            out.host[hostLen++] = *p++;
        }
        out.host[hostLen] = '\0';
        out.port = 80u;
        if (*p == ':') {
            ++p;
            uint32_t port = 0u;
            if (*p < '0' || *p > '9') {
                err = WeatherSyncError::kMissingConfig;
                return false;
            }
            while (*p >= '0' && *p <= '9') {
                port = port * 10u + static_cast<uint32_t>(*p - '0');
                if (port > 65535u) {
                    err = WeatherSyncError::kMissingConfig;
                    return false;
                }
                ++p;
            }
            if (port == 0u || (*p != '\0' && *p != '/')) {
                err = WeatherSyncError::kMissingConfig;
                return false;
            }
            out.port = static_cast<uint16_t>(port);
        }
        if (*p == '\0') {
            out.path[0] = '/';
            out.path[1] = '\0';
        } else {
            size_t pos = 0u;
            if (!appendStr(out.path, sizeof(out.path), pos, p)) {
                err = WeatherSyncError::kMissingConfig;
                return false;
            }
        }
        return true;
    }

    if (provider == WeatherProvider::kXiaomi) {
        // Optional "locationKey|CityName" or "101010100|北京" syntax.
        char keyBuf[64]{};
        size_t keyLen = 0u;
        const char* p = location;
        while (*p && *p != '|' && keyLen + 1u < sizeof(keyBuf)) keyBuf[keyLen++] = *p++;
        keyBuf[keyLen] = '\0';
        if (keyLen == 0u) {
            err = WeatherSyncError::kMissingConfig;
            return false;
        }
        INKSLIP_PGM_STRNCPY(out.host, INKSLIP_PSTR("weatherapi.market.xiaomi.com"), sizeof(out.host) - 1u);
        out.port = 80u;
        size_t pos = 0u;
        if (!appendPgm(out.path, sizeof(out.path), pos,
                       INKSLIP_PSTR("/wtr-v3/weather/all?latitude=0&longitude=0&locationKey="))) {
            err = WeatherSyncError::kMissingConfig;
            return false;
        }
        const bool hasPrefix = std::strchr(keyBuf, ':') != nullptr;
        if (!hasPrefix && !appendPgm(out.path, sizeof(out.path), pos, INKSLIP_PSTR("weathercn%3A"))) {
            err = WeatherSyncError::kMissingConfig;
            return false;
        }
        if (!appendEncoded(out.path, sizeof(out.path), pos, keyBuf) ||
            !appendPgm(out.path, sizeof(out.path), pos,
                       INKSLIP_PSTR("&days=3&appKey=weather20151024&sign=zUFJoAR2ZVrDy1vF3D07&isGlobal=false&locale=zh_cn"))) {
            err = WeatherSyncError::kMissingConfig;
            return false;
        }
        return true;
    }

    if (!apiKey || apiKey[0] == '\0') {
        err = WeatherSyncError::kMissingConfig;
        return false;
    }

    size_t pos = 0u;
    if (provider == WeatherProvider::kSeniverse) {
        INKSLIP_PGM_STRNCPY(out.host, INKSLIP_PSTR("api.seniverse.com"), sizeof(out.host) - 1u);
        out.port = 80u;
        const char* ep = (step == 0u) ? INKSLIP_PSTR("/v3/weather/now.json?key=")
                                      : INKSLIP_PSTR("/v3/weather/daily.json?key=");
        const char* tail = (step == 0u) ? INKSLIP_PSTR("&language=zh-Hans&unit=c")
                                        : INKSLIP_PSTR("&language=zh-Hans&unit=c&start=0&days=3");
        if (!appendPgm(out.path, sizeof(out.path), pos, ep) ||
            !appendEncoded(out.path, sizeof(out.path), pos, apiKey) ||
            !appendPgm(out.path, sizeof(out.path), pos, INKSLIP_PSTR("&location=")) ||
            !appendEncoded(out.path, sizeof(out.path), pos, location) ||
            !appendPgm(out.path, sizeof(out.path), pos, tail)) {
            err = WeatherSyncError::kMissingConfig;
            return false;
        }
        return true;
    }

    if (provider == WeatherProvider::kAmap) {
        INKSLIP_PGM_STRNCPY(out.host, INKSLIP_PSTR("restapi.amap.com"), sizeof(out.host) - 1u);
        out.port = 80u;
        const char* ext = (step == 0u) ? INKSLIP_PSTR("&extensions=base")
                                       : INKSLIP_PSTR("&extensions=all");
        if (!appendPgm(out.path, sizeof(out.path), pos, INKSLIP_PSTR("/v3/weather/weatherInfo?key=")) ||
            !appendEncoded(out.path, sizeof(out.path), pos, apiKey) ||
            !appendPgm(out.path, sizeof(out.path), pos, INKSLIP_PSTR("&city=")) ||
            !appendEncoded(out.path, sizeof(out.path), pos, location) ||
            !appendPgm(out.path, sizeof(out.path), pos, ext)) {
            err = WeatherSyncError::kMissingConfig;
            return false;
        }
        return true;
    }

    err = WeatherSyncError::kMissingConfig;
    return false;
}

WeatherCondCode mapSeniverseCode(int code) {
    if (code >= 0 && code <= 3) return WeatherCondCode::kClear;
    if (code >= 4 && code <= 8) return WeatherCondCode::kCloudy;
    if (code == 9) return WeatherCondCode::kOvercast;
    if (code == 10) return WeatherCondCode::kShowers;
    if (code == 11 || code == 12) return WeatherCondCode::kStorm;
    if (code == 13) return WeatherCondCode::kDrizzle;
    if (code == 14 || code == 19) return WeatherCondCode::kRain;
    if (code >= 15 && code <= 18) return WeatherCondCode::kHeavyRain;
    if (code == 21) return WeatherCondCode::kSnowShowers;
    if (code == 20 || (code >= 22 && code <= 25)) return WeatherCondCode::kSnow;
    if (code >= 26 && code <= 31) return WeatherCondCode::kFog;
    if (code >= 32 && code <= 36) return WeatherCondCode::kWindy;
    return WeatherCondCode::kCustom;
}

namespace {

// Compact parallel PROGMEM tables aligned with ClassIsland's Assets/XiaomiWeather/xiaomi_weather_status.json.
// Avoids GCC emitting a 303-entry dense CSWTCH table in ESP8266 DRAM for sparse codes 301/302
// and replaces the padded 39 x 24 B = 936 B struct table with 527 B total (saving 409 B).
constexpr size_t kXiaomiCodeCount = 39u;

constexpr uint16_t kXiaomiCodeIds[kXiaomiCodeCount] INKSLIP_PROGMEM = {
    0u,  1u,  2u,  3u,  4u,  5u,  6u,  7u,  8u,  9u,
    10u, 11u, 12u, 13u, 14u, 15u, 16u, 17u, 18u, 19u,
    20u, 21u, 22u, 23u, 24u, 25u, 26u, 27u, 28u, 29u,
    30u, 31u, 32u, 33u, 34u, 35u, 53u, 301u, 302u,
};

constexpr uint8_t kXiaomiCodeConds[kXiaomiCodeCount] INKSLIP_PROGMEM = {
    static_cast<uint8_t>(WeatherCondCode::kClear),
    static_cast<uint8_t>(WeatherCondCode::kCloudy),
    static_cast<uint8_t>(WeatherCondCode::kOvercast),
    static_cast<uint8_t>(WeatherCondCode::kShowers),
    static_cast<uint8_t>(WeatherCondCode::kStorm),
    static_cast<uint8_t>(WeatherCondCode::kStorm),
    static_cast<uint8_t>(WeatherCondCode::kSnowShowers),
    static_cast<uint8_t>(WeatherCondCode::kDrizzle),
    static_cast<uint8_t>(WeatherCondCode::kRain),
    static_cast<uint8_t>(WeatherCondCode::kHeavyRain),
    static_cast<uint8_t>(WeatherCondCode::kHeavyRain),
    static_cast<uint8_t>(WeatherCondCode::kHeavyRain),
    static_cast<uint8_t>(WeatherCondCode::kHeavyRain),
    static_cast<uint8_t>(WeatherCondCode::kSnowShowers),
    static_cast<uint8_t>(WeatherCondCode::kSnow),
    static_cast<uint8_t>(WeatherCondCode::kSnow),
    static_cast<uint8_t>(WeatherCondCode::kSnow),
    static_cast<uint8_t>(WeatherCondCode::kSnow),
    static_cast<uint8_t>(WeatherCondCode::kFog),
    static_cast<uint8_t>(WeatherCondCode::kRain),
    static_cast<uint8_t>(WeatherCondCode::kFog),
    static_cast<uint8_t>(WeatherCondCode::kRain),
    static_cast<uint8_t>(WeatherCondCode::kHeavyRain),
    static_cast<uint8_t>(WeatherCondCode::kHeavyRain),
    static_cast<uint8_t>(WeatherCondCode::kHeavyRain),
    static_cast<uint8_t>(WeatherCondCode::kHeavyRain),
    static_cast<uint8_t>(WeatherCondCode::kSnow),
    static_cast<uint8_t>(WeatherCondCode::kSnow),
    static_cast<uint8_t>(WeatherCondCode::kSnow),
    static_cast<uint8_t>(WeatherCondCode::kFog),
    static_cast<uint8_t>(WeatherCondCode::kFog),
    static_cast<uint8_t>(WeatherCondCode::kFog),
    static_cast<uint8_t>(WeatherCondCode::kWindy),
    static_cast<uint8_t>(WeatherCondCode::kStorm),
    static_cast<uint8_t>(WeatherCondCode::kSnowShowers),
    static_cast<uint8_t>(WeatherCondCode::kFog),
    static_cast<uint8_t>(WeatherCondCode::kFog),
    static_cast<uint8_t>(WeatherCondCode::kRain),
    static_cast<uint8_t>(WeatherCondCode::kSnow),
};

// Flat NUL-terminated UTF-8 pool; code 25 reuses "特大暴雨" at offset 96 (from code 12).
static const char kXiaomiCodeTextPool[] INKSLIP_PROGMEM =
    "晴\0"           //   0 (4 B)
    "多云\0"         //   4 (7 B)
    "阴\0"           //  11 (4 B)
    "阵雨\0"         //  15 (7 B)
    "雷阵雨\0"       //  22 (10 B)
    "雷雨伴冰雹\0"   //  32 (16 B)
    "雨夹雪\0"       //  48 (10 B)
    "小雨\0"         //  58 (7 B)
    "中雨\0"         //  65 (7 B)
    "大雨\0"         //  72 (7 B)
    "暴雨\0"         //  79 (7 B)
    "大暴雨\0"       //  86 (10 B)
    "特大暴雨\0"     //  96 (13 B, shared by codes 12 and 25)
    "阵雪\0"         // 109 (7 B)
    "小雪\0"         // 116 (7 B)
    "中雪\0"         // 123 (7 B)
    "大雪\0"         // 130 (7 B)
    "暴雪\0"         // 137 (7 B)
    "雾\0"           // 144 (4 B)
    "冻雨\0"         // 148 (7 B)
    "沙尘暴\0"       // 155 (10 B)
    "小到中雨\0"     // 165 (13 B)
    "中到大雨\0"     // 178 (13 B)
    "大到暴雨\0"     // 191 (13 B)
    "暴雨到大暴雨\0" // 204 (19 B)
    "小到中雪\0"     // 223 (13 B)
    "中到大雪\0"     // 236 (13 B)
    "大到暴雪\0"     // 249 (13 B)
    "浮尘\0"         // 262 (7 B)
    "扬沙\0"         // 269 (7 B)
    "强沙尘暴\0"     // 276 (13 B)
    "飑\0"           // 289 (4 B)
    "龙卷风\0"       // 293 (10 B)
    "高吹雪\0"       // 303 (10 B)
    "轻雾\0"         // 313 (7 B)
    "霾\0"           // 320 (4 B)
    "雨\0"           // 324 (4 B)
    "雪";            // 328 (4 B, implicit trailing NUL)

constexpr uint16_t kXiaomiCodeTextOff[kXiaomiCodeCount] INKSLIP_PROGMEM = {
    0u,   4u,   11u,  15u,  22u,  32u,  48u,  58u,  65u,  72u,
    79u,  86u,  96u,  109u, 116u, 123u, 130u, 137u, 144u, 148u,
    155u, 165u, 178u, 191u, 204u, 96u,  223u, 236u, 249u, 262u,
    269u, 276u, 289u, 293u, 303u, 313u, 320u, 324u, 328u,
};

static_assert(sizeof(kXiaomiCodeTextPool) == 332u, "kXiaomiCodeTextOff out of sync");

int findXiaomiCodeIndex(int code) {
    if (code < 0 || code > 0xFFFF) return -1;
    const uint16_t target = static_cast<uint16_t>(code);
    for (size_t i = 0u; i < kXiaomiCodeCount; ++i) {
        if (INKSLIP_PGM_READ_U16(&kXiaomiCodeIds[i]) == target) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

}  // namespace

WeatherCondCode mapXiaomiCode(int code) {
    const int idx = findXiaomiCodeIndex(code);
    if (idx >= 0) {
        return static_cast<WeatherCondCode>(INKSLIP_PGM_READ_U8(&kXiaomiCodeConds[idx]));
    }
    return WeatherCondCode::kCustom;
}

const char* xiaomiConditionText(int code, char* out, size_t cap) {
    if (!out || cap == 0u) return "";
    const int idx = findXiaomiCodeIndex(code);
    if (idx >= 0) {
        const uint16_t off = INKSLIP_PGM_READ_U16(&kXiaomiCodeTextOff[idx]);
        char buf[20];
        INKSLIP_PGM_STRNCPY(buf, kXiaomiCodeTextPool + off, sizeof(buf) - 1u);
        buf[sizeof(buf) - 1u] = '\0';
        copyTruncUtf8(out, cap, buf);
        return out;
    }
    INKSLIP_PGM_STRNCPY(out, INKSLIP_PSTR("未知"), cap - 1u);
    out[cap - 1u] = '\0';
    return out;
}

uint8_t beaufortFromKmhTenths(int kmhTenths) {
    if (kmhTenths < 10) return 0u;
    if (kmhTenths < 60) return 1u;
    if (kmhTenths < 120) return 2u;
    if (kmhTenths < 200) return 3u;
    if (kmhTenths < 290) return 4u;
    if (kmhTenths < 390) return 5u;
    if (kmhTenths < 500) return 6u;
    if (kmhTenths < 620) return 7u;
    if (kmhTenths < 750) return 8u;
    if (kmhTenths < 890) return 9u;
    if (kmhTenths < 1030) return 10u;
    if (kmhTenths < 1180) return 11u;
    return 12u;
}

// --- Zero-heap Xiaomi Weather streaming JSON filter ---
void XiaomiWeatherFilter::reset(const char* location) {
    std::memset(static_cast<void*>(this), 0, sizeof(*this));
    curTempTenths_ = WeatherSnapshot::kTempUnset;
    curHumiPct_ = WeatherSnapshot::kMetricUnknown;
    curWeatherCode_ = -1;
    curWindScale_ = WeatherSnapshot::kMetricUnknown;
    for (uint8_t i = 0u; i < 3u; ++i) {
        dayFromTemp_[i] = WeatherSnapshot::kTempUnset;
        dayToTemp_[i] = WeatherSnapshot::kTempUnset;
        dayFromCode_[i] = -1;
        dayPop_[i] = -1;
    }
    if (location) {
        const char* bar = std::strchr(location, '|');
        if (bar && bar[1] != '\0') {
            copyTruncUtf8(city_, sizeof(city_), bar + 1);
        }
    }
}

XiaomiWeatherFilter::Node XiaomiWeatherFilter::childNodeForKey(Node parent, const char* key) const {
    switch (parent) {
        case Node::kRoot:
            if (INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("current")) == 0) return Node::kCurrent;
            if (INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("forecastDaily")) == 0) return Node::kDaily;
            return Node::kIgnore;
        case Node::kCurrent:
            if (INKSLIP_PGM_STRCMP(key, kKeyTemperature) == 0) return Node::kCurTemp;
            if (INKSLIP_PGM_STRCMP(key, kKeyHumidity) == 0) return Node::kCurHumi;
            if (INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("wind")) == 0) return Node::kCurWind;
            return Node::kIgnore;
        case Node::kCurWind:
            if (INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("speed")) == 0) return Node::kCurWindSpeed;
            return Node::kIgnore;
        case Node::kDaily:
            if (INKSLIP_PGM_STRCMP(key, kKeyTemperature) == 0) return Node::kDailyTemp;
            if (INKSLIP_PGM_STRCMP(key, kKeyWeather) == 0) return Node::kDailyWeather;
            if (INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("precipitationProbability")) == 0) return Node::kDailyPop;
            return Node::kIgnore;
        case Node::kDailyTemp:
            if (INKSLIP_PGM_STRCMP(key, kKeyValue) == 0) return Node::kDailyTempArr;
            return Node::kIgnore;
        case Node::kDailyWeather:
            if (INKSLIP_PGM_STRCMP(key, kKeyValue) == 0) return Node::kDailyWeatherArr;
            return Node::kIgnore;
        case Node::kDailyPop:
            if (INKSLIP_PGM_STRCMP(key, kKeyValue) == 0) return Node::kDailyPopArr;
            return Node::kIgnore;
        default:
            return Node::kIgnore;
    }
}

bool XiaomiWeatherFilter::isTrackedLeaf() const {
    if (depth_ == 0u) return false;
    const Node parent = nodes_[depth_ - 1u];
    switch (parent) {
        case Node::kCurrent:
            return INKSLIP_PGM_STRCMP(key_, kKeyWeather) == 0;
        case Node::kCurTemp:
        case Node::kCurHumi:
        case Node::kCurWindSpeed:
            return INKSLIP_PGM_STRCMP(key_, kKeyValue) == 0;
        case Node::kDailyTempItem:
            return INKSLIP_PGM_STRCMP(key_, kKeyFrom) == 0 ||
                   INKSLIP_PGM_STRCMP(key_, kKeyTo) == 0;
        case Node::kDailyWeatherItem:
            return INKSLIP_PGM_STRCMP(key_, kKeyFrom) == 0;
        case Node::kDailyPopArr:
            return arrIdx_[2] < 3u;
        default:
            return false;
    }
}

void XiaomiWeatherFilter::applyLeaf(const char* text) {
    if (depth_ == 0u || !text || text[0] == '\0') return;
    const Node parent = nodes_[depth_ - 1u];
    int v = 0;
    int16_t t = 0;
    switch (parent) {
        case Node::kCurrent:
            if (INKSLIP_PGM_STRCMP(key_, kKeyWeather) == 0 &&
                parseIntRange(text, 0, 999, v)) {
                curWeatherCode_ = static_cast<int16_t>(v);
                hasCurWeather_ = true;
            }
            break;
        case Node::kCurTemp:
            if (INKSLIP_PGM_STRCMP(key_, kKeyValue) == 0 &&
                WeatherStore::parseTenths(text, t)) {
                curTempTenths_ = t;
                hasCurTemp_ = true;
            }
            break;
        case Node::kCurHumi:
            if (INKSLIP_PGM_STRCMP(key_, kKeyValue) == 0 &&
                parseIntRange(text, 0, 100, v)) {
                curHumiPct_ = static_cast<uint8_t>(v);
            }
            break;
        case Node::kCurWindSpeed:
            if (INKSLIP_PGM_STRCMP(key_, kKeyValue) == 0) {
                int16_t kmh10 = 0;
                if (WeatherStore::parseTenths(text, kmh10) && kmh10 >= 0) {
                    curWindScale_ = beaufortFromKmhTenths(kmh10);
                }
            }
            break;
        case Node::kDailyTempItem: {
            const uint8_t idx = arrIdx_[0];
            if (idx < 3u && WeatherStore::parseTenths(text, t)) {
                if (INKSLIP_PGM_STRCMP(key_, kKeyFrom) == 0) dayFromTemp_[idx] = t;
                else if (INKSLIP_PGM_STRCMP(key_, kKeyTo) == 0) dayToTemp_[idx] = t;
            }
            break;
        }
        case Node::kDailyWeatherItem: {
            const uint8_t idx = arrIdx_[1];
            if (idx < 3u && INKSLIP_PGM_STRCMP(key_, kKeyFrom) == 0 &&
                parseIntRange(text, 0, 999, v)) {
                dayFromCode_[idx] = static_cast<int16_t>(v);
            }
            break;
        }
        case Node::kDailyPopArr: {
            const uint8_t idx = arrIdx_[2];
            if (idx < 3u && parseIntRange(text, 0, 100, v)) {
                dayPop_[idx] = static_cast<int8_t>(v);
            }
            break;
        }
        default:
            break;
    }
}

bool XiaomiWeatherFilter::beginContainer(bool isArray) {
    if (depth_ >= kMaxDepth) return false;
    Node next = Node::kIgnore;
    if (depth_ == 0u) {
        if (isArray) return false;
        next = Node::kRoot;
    } else {
        const Node parent = nodes_[depth_ - 1u];
        if (isArray) {
            if (parent == Node::kDailyTemp || parent == Node::kDailyWeather || parent == Node::kDailyPop) {
                next = childNodeForKey(parent, key_);
                if (next == Node::kDailyTempArr) arrIdx_[0] = 0u;
                else if (next == Node::kDailyWeatherArr) arrIdx_[1] = 0u;
                else if (next == Node::kDailyPopArr) arrIdx_[2] = 0u;
            }
        } else {
            if (parent == Node::kDailyTempArr && arrIdx_[0] < 3u) next = Node::kDailyTempItem;
            else if (parent == Node::kDailyWeatherArr && arrIdx_[1] < 3u) next = Node::kDailyWeatherItem;
            else next = childNodeForKey(parent, key_);
        }
    }
    nodes_[depth_] = next;
    const uint8_t byteIdx = static_cast<uint8_t>(depth_ >> 3u);
    const uint8_t bit = static_cast<uint8_t>(1u << (depth_ & 7u));
    if (isArray) arrDepthMask_[byteIdx] |= bit;
    else arrDepthMask_[byteIdx] &= static_cast<uint8_t>(~bit);
    ++depth_;
    key_[0] = '\0';
    keyLen_ = 0u;
    expectingKey_ = !isArray;
    state_ = State::kValueStart;
    return true;
}

bool XiaomiWeatherFilter::advanceArrayItem() {
    if (depth_ == 0u) return false;
    const Node cur = nodes_[depth_ - 1u];
    if (cur == Node::kDailyTempArr && arrIdx_[0] < 255u) ++arrIdx_[0];
    else if (cur == Node::kDailyWeatherArr && arrIdx_[1] < 255u) ++arrIdx_[1];
    else if (cur == Node::kDailyPopArr && arrIdx_[2] < 255u) ++arrIdx_[2];
    return true;
}

bool XiaomiWeatherFilter::endContainer(bool isArray) {
    if (depth_ == 0u) return false;
    const uint8_t top = static_cast<uint8_t>(depth_ - 1u);
    const bool topIsArray = (arrDepthMask_[top >> 3u] & (1u << (top & 7u))) != 0u;
    if (topIsArray != isArray) return false;
    --depth_;
    key_[0] = '\0';
    keyLen_ = 0u;
    expectingKey_ = false;
    state_ = State::kAfterValue;
    return true;
}

bool XiaomiWeatherFilter::closeValue() {
    state_ = State::kAfterValue;
    return true;
}

bool XiaomiWeatherFilter::feed(const char* data, size_t len) {
    if (!data && len) return false;
    for (size_t i = 0u; i < len; ++i) {
        if (!feed(data[i])) return false;
    }
    return true;
}

namespace {

bool isJsonWs(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

enum class JsonLexerState : uint8_t {
    kValueStart = 0,
    kInKey = 1,
    kAfterKey = 2,
    kInString = 3,
    kInScalar = 4,
    kAfterValue = 5,
};

struct StreamJsonLexer {
    uint8_t* state;
    uint8_t* depth;
    bool* inEscape;
    uint8_t* unicodeSkip;
    bool* expectingKey;
    bool* failed;
    size_t* bytesRead;
    size_t maxBytes;
    char* key;
    uint8_t keyCap;
    uint8_t* keyLen;
    char* val;
    uint8_t valCap;
    uint8_t* valLen;
    bool captureScalar;
    void* user;
    bool (*shouldCaptureKey)(void* user);
    bool (*shouldCaptureVal)(void* user);
    bool (*onLeaf)(void* user, const char* text);
    bool (*onComma)(void* user);
    bool (*onContainer)(void* user, bool open, bool isArray);
};

bool stepStreamJson(const StreamJsonLexer& j, char ch) {
    if (*j.failed || *j.bytesRead >= j.maxBytes) {
        *j.failed = true;
        return false;
    }
    ++(*j.bytesRead);
    const unsigned char u = static_cast<unsigned char>(ch);
    auto st = static_cast<JsonLexerState>(*j.state);

    if (st == JsonLexerState::kInScalar) {
        if (isJsonWs(u) || u == ',' || u == '}' || u == ']') {
            if (j.captureScalar) {
                j.val[*j.valLen] = '\0';
                if (j.shouldCaptureVal(j.user)) (void)j.onLeaf(j.user, j.val);
            }
            *j.valLen = 0u;
            *j.state = static_cast<uint8_t>(JsonLexerState::kAfterValue);
            if (isJsonWs(u)) return true;
            st = JsonLexerState::kAfterValue;
        } else {
            if (j.captureScalar && j.shouldCaptureVal(j.user) && *j.valLen + 1u < j.valCap) {
                j.val[(*j.valLen)++] = ch;
            }
            return true;
        }
    }

    if (st == JsonLexerState::kInKey || st == JsonLexerState::kInString) {
        if (u == '\0' || u < 0x20u) {
            *j.failed = true;
            return false;
        }
        if (*j.unicodeSkip > 0u) {
            --(*j.unicodeSkip);
            return true;
        }
        if (*j.inEscape) {
            *j.inEscape = false;
            if (ch == 'u') {
                *j.unicodeSkip = 4u;
            } else if (st == JsonLexerState::kInString && j.shouldCaptureVal(j.user) &&
                       *j.valLen + 1u < j.valCap) {
                j.val[(*j.valLen)++] = ch;
            }
            return true;
        }
        if (ch == '\\') {
            *j.inEscape = true;
            return true;
        }
        if (ch == '"') {
            if (st == JsonLexerState::kInKey) {
                j.key[*j.keyLen] = '\0';
                *j.state = static_cast<uint8_t>(JsonLexerState::kAfterKey);
            } else {
                j.val[*j.valLen] = '\0';
                if (j.shouldCaptureVal(j.user)) (void)j.onLeaf(j.user, j.val);
                *j.valLen = 0u;
                *j.state = static_cast<uint8_t>(JsonLexerState::kAfterValue);
            }
            return true;
        }
        if (st == JsonLexerState::kInKey) {
            if (j.shouldCaptureKey(j.user) && *j.keyLen + 1u < j.keyCap) {
                j.key[(*j.keyLen)++] = ch;
            }
        } else if (j.shouldCaptureVal(j.user) && *j.valLen + 1u < j.valCap) {
            j.val[(*j.valLen)++] = ch;
        }
        return true;
    }

    if (isJsonWs(u)) return true;

    if (st == JsonLexerState::kAfterKey) {
        if (ch != ':') {
            *j.failed = true;
            return false;
        }
        *j.expectingKey = false;
        *j.state = static_cast<uint8_t>(JsonLexerState::kValueStart);
        return true;
    }

    if (st == JsonLexerState::kAfterValue) {
        if (*j.depth == 0u) {
            *j.failed = true;
            return false;
        }
        if (ch == ',') {
            return j.onComma(j.user);
        }
        if (ch == '}' || ch == ']') {
            if (!j.onContainer(j.user, false, ch == ']')) {
                *j.failed = true;
                return false;
            }
            return true;
        }
        *j.failed = true;
        return false;
    }

    // kValueStart
    if (ch == '{' || ch == '[') {
        if (!j.onContainer(j.user, true, ch == '[')) {
            *j.failed = true;
            return false;
        }
        return true;
    }
    if (ch == '}' || ch == ']') {
        if (!j.onContainer(j.user, false, ch == ']')) {
            *j.failed = true;
            return false;
        }
        return true;
    }
    if (ch == '"') {
        if (*j.expectingKey) {
            *j.state = static_cast<uint8_t>(JsonLexerState::kInKey);
        } else {
            *j.valLen = 0u;
            j.val[0] = '\0';
            *j.state = static_cast<uint8_t>(JsonLexerState::kInString);
        }
        return true;
    }
    if (ch == '-' || (ch >= '0' && ch <= '9') || ch == 't' || ch == 'f' || ch == 'n') {
        if (j.captureScalar) {
            *j.valLen = 0u;
            if (j.shouldCaptureVal(j.user) && j.valCap > 1u) j.val[(*j.valLen)++] = ch;
        }
        *j.state = static_cast<uint8_t>(JsonLexerState::kInScalar);
        return true;
    }
    *j.failed = true;
    return false;
}

}  // namespace

bool XiaomiWeatherFilter::feed(char ch) {
    auto shouldKey = [](void* u) -> bool {
        const auto* f = static_cast<XiaomiWeatherFilter*>(u);
        return f->depth_ > 0u && f->nodes_[f->depth_ - 1u] != Node::kIgnore;
    };
    auto shouldVal = [](void* u) -> bool {
        return static_cast<XiaomiWeatherFilter*>(u)->isTrackedLeaf();
    };
    auto onLeaf = [](void* u, const char* text) -> bool {
        static_cast<XiaomiWeatherFilter*>(u)->applyLeaf(text);
        return true;
    };
    auto onComma = [](void* u) -> bool {
        auto* f = static_cast<XiaomiWeatherFilter*>(u);
        const uint8_t top = static_cast<uint8_t>(f->depth_ - 1u);
        const bool topIsArray = (f->arrDepthMask_[top >> 3u] & (1u << (top & 7u))) != 0u;
        if (topIsArray) {
            (void)f->advanceArrayItem();
            f->expectingKey_ = false;
        } else {
            f->keyLen_ = 0u;
            f->key_[0] = '\0';
            f->expectingKey_ = true;
        }
        f->state_ = State::kValueStart;
        return true;
    };
    auto onContainer = [](void* u, bool open, bool isArray) -> bool {
        auto* f = static_cast<XiaomiWeatherFilter*>(u);
        return open ? f->beginContainer(isArray) : f->endContainer(isArray);
    };
    const StreamJsonLexer lex{
        reinterpret_cast<uint8_t*>(&state_), &depth_, &inEscape_, &unicodeSkip_, &expectingKey_,
        &failed_, &bytesRead_, kMaxStreamBytes, key_, sizeof(key_), &keyLen_, val_, sizeof(val_),
        &valLen_, true, this, shouldKey, shouldVal, onLeaf, onComma, onContainer,
    };
    return stepStreamJson(lex, ch);
}

bool XiaomiWeatherFilter::finish(WeatherSnapshot& inout) {
    if (failed_ || depth_ != 0u || state_ != State::kAfterValue) return false;
    if (!hasCurTemp_ || !hasCurWeather_) return false;

    if (city_[0] != '\0') copyTruncUtf8(inout.city, sizeof(inout.city), city_);
    inout.tempTenths = curTempTenths_;
    inout.humidityPct = curHumiPct_;
    inout.windScale = curWindScale_;
    inout.condCode = static_cast<uint8_t>(mapXiaomiCode(curWeatherCode_));
    xiaomiConditionText(curWeatherCode_, inout.condition, sizeof(inout.condition));

    uint8_t count = 0u;
    for (uint8_t i = 0u; i < 3u; ++i) {
        if (dayFromTemp_[i] == WeatherSnapshot::kTempUnset ||
            dayToTemp_[i] == WeatherSnapshot::kTempUnset) {
            break;
        }
        int8_t lo = static_cast<int8_t>(WeatherStore::roundTenths(dayToTemp_[i]));
        int8_t hi = static_cast<int8_t>(WeatherStore::roundTenths(dayFromTemp_[i]));
        if (lo > hi) {
            const int8_t tmp = lo;
            lo = hi;
            hi = tmp;
        }
        WeatherForecastDay day{};
        day.lowC = lo;
        day.highC = hi;
        const int dc = dayFromCode_[i] >= 0 ? dayFromCode_[i] : curWeatherCode_;
        xiaomiConditionText(dc, day.cond, sizeof(day.cond));
        inout.days[count] = day;
        inout.dayCondCodes[count] = static_cast<uint8_t>(mapXiaomiCode(dc));
        inout.dayPopPct[count] =
            dayPop_[i] >= 0 ? static_cast<uint8_t>(dayPop_[i]) : WeatherSnapshot::kMetricUnknown;
        inout.dayLabelSlots[count] = static_cast<uint8_t>(
            count == 0u ? WeatherDaySlot::kToday
                        : (count == 1u ? WeatherDaySlot::kTomorrow
                                       : WeatherDaySlot::kDay3));
        if (count == 0u) {
            inout.minTenths = static_cast<int16_t>(lo * 10);
            inout.maxTenths = static_cast<int16_t>(hi * 10);
        }
        ++count;
    }
    if (count == 0u) return false;
    inout.forecastCount = count;
    return true;
}

// --- Zero-heap Xiaomi Weather city search / hots streaming parser ---
void XiaomiCityFilter::reset() {
    std::memset(static_cast<void*>(this), 0, sizeof(*this));
}

bool XiaomiCityFilter::feed(const char* data, size_t len) {
    if (!data && len) return false;
    for (size_t i = 0u; i < len; ++i) {
        if (!feed(data[i])) return false;
    }
    return true;
}

bool XiaomiCityFilter::feed(char ch) {
    auto shouldKey = [](void* u) -> bool {
        return static_cast<XiaomiCityFilter*>(u)->depth_ == 2u;
    };
    auto shouldVal = [](void* u) -> bool {
        const auto* f = static_cast<XiaomiCityFilter*>(u);
        return f->depth_ == 2u && f->count_ < kMaxCities;
    };
    auto onLeaf = [](void* u, const char* text) -> bool {
        auto* f = static_cast<XiaomiCityFilter*>(u);
        if (INKSLIP_PGM_STRCMP(f->key_, kKeyName) == 0) {
            copyTruncUtf8(f->cur_.name, sizeof(f->cur_.name), text);
        } else if (INKSLIP_PGM_STRCMP(f->key_, INKSLIP_PSTR("affiliation")) == 0) {
            copyTruncUtf8(f->cur_.affiliation, sizeof(f->cur_.affiliation), text);
        } else if (INKSLIP_PGM_STRCMP(f->key_, INKSLIP_PSTR("locationKey")) == 0) {
            copyTruncUtf8(f->cur_.locationKey, sizeof(f->cur_.locationKey), text);
        }
        return true;
    };
    auto onComma = [](void* u) -> bool {
        auto* f = static_cast<XiaomiCityFilter*>(u);
        const bool topIsArray = (f->arrDepthMask_ & (1u << (f->depth_ - 1u))) != 0u;
        f->key_[0] = '\0';
        f->keyLen_ = 0u;
        f->expectingKey_ = !topIsArray;
        f->state_ = State::kValueStart;
        return true;
    };
    auto onContainer = [](void* u, bool open, bool isArray) -> bool {
        auto* f = static_cast<XiaomiCityFilter*>(u);
        if (open) {
            if (f->depth_ >= 8u || (f->depth_ == 0u && !isArray)) return false;
            if (isArray) f->arrDepthMask_ |= static_cast<uint8_t>(1u << f->depth_);
            else f->arrDepthMask_ &= static_cast<uint8_t>(~(1u << f->depth_));
            ++f->depth_;
            if (!isArray && f->depth_ == 2u) f->cur_ = XiaomiCity{};
            f->key_[0] = '\0';
            f->keyLen_ = 0u;
            f->expectingKey_ = !isArray;
            f->state_ = State::kValueStart;
            return true;
        }
        if (f->depth_ == 0u) return false;
        const bool topIsArray = (f->arrDepthMask_ & (1u << (f->depth_ - 1u))) != 0u;
        if (topIsArray != isArray) return false;
        if (f->state_ == State::kAfterValue && !isArray && f->depth_ == 2u &&
            f->count_ < kMaxCities && f->cur_.name[0] != '\0' && f->cur_.locationKey[0] != '\0') {
            f->cities_[f->count_++] = f->cur_;
        }
        --f->depth_;
        f->key_[0] = '\0';
        f->keyLen_ = 0u;
        f->expectingKey_ = false;
        f->state_ = State::kAfterValue;
        return true;
    };
    const StreamJsonLexer lex{
        reinterpret_cast<uint8_t*>(&state_), &depth_, &inEscape_, &unicodeSkip_, &expectingKey_,
        &failed_, &bytesRead_, kMaxStreamBytes, key_, sizeof(key_), &keyLen_, val_, sizeof(val_),
        &valLen_, false, this, shouldKey, shouldVal, onLeaf, onComma, onContainer,
    };
    return stepStreamJson(lex, ch);
}

WeatherCondCode mapChineseWeatherText(const char* text) {
    if (!text || text[0] == '\0') return WeatherCondCode::kCustom;
    if (hasSubstrPgm(text, INKSLIP_PSTR("\xE9\x9B\xB7")) ||
        hasSubstrPgm(text, INKSLIP_PSTR("\xE6\x9A\xB4\xE9\xA3\x8E"))) {
        return WeatherCondCode::kStorm;
    }
    if (hasSubstrPgm(text, INKSLIP_PSTR("\xE6\x9A\xB4\xE9\x9B\xA8")) ||
        hasSubstrPgm(text, INKSLIP_PSTR("\xE5\xA4\xA7\xE9\x9B\xA8"))) {
        return WeatherCondCode::kHeavyRain;
    }
    if (hasSubstrPgm(text, INKSLIP_PSTR("\xE9\x98\xB5\xE9\x9B\xA8"))) return WeatherCondCode::kShowers;
    if (hasSubstrPgm(text, INKSLIP_PSTR("\xE5\xB0\x8F\xE9\x9B\xA8")) ||
        hasSubstrPgm(text, INKSLIP_PSTR("\xE6\xAF\x9B\xE6\xAF\x9B\xE9\x9B\xA8")) ||
        hasSubstrPgm(text, INKSLIP_PSTR("\xE7\xBB\x86\xE9\x9B\xA8"))) {
        return WeatherCondCode::kDrizzle;
    }
    if (hasSubstrPgm(text, INKSLIP_PSTR("\xE9\x98\xB5\xE9\x9B\xAA"))) return WeatherCondCode::kSnowShowers;
    if (hasSubstrPgm(text, INKSLIP_PSTR("\xE9\x9B\xAA")) ||
        hasSubstrPgm(text, INKSLIP_PSTR("\xE5\x86\xB0\xE9\x9B\xB9"))) {
        return WeatherCondCode::kSnow;
    }
    if (hasSubstrPgm(text, INKSLIP_PSTR("\xE9\x9B\xA8"))) return WeatherCondCode::kRain;
    if (hasSubstrPgm(text, INKSLIP_PSTR("\xE9\x9B\xBE")) ||
        hasSubstrPgm(text, INKSLIP_PSTR("\xE9\x9C\xBE")) ||
        hasSubstrPgm(text, INKSLIP_PSTR("\xE6\xB2\x99")) ||
        hasSubstrPgm(text, INKSLIP_PSTR("\xE5\xB0\x98"))) {
        return WeatherCondCode::kFog;
    }
    if (hasSubstrPgm(text, INKSLIP_PSTR("\xE9\x98\xB4"))) return WeatherCondCode::kOvercast;
    if (hasSubstrPgm(text, INKSLIP_PSTR("\xE4\xBA\x91"))) return WeatherCondCode::kCloudy;
    if (hasSubstrPgm(text, INKSLIP_PSTR("\xE6\x99\xB4"))) return WeatherCondCode::kClear;
    if (hasSubstrPgm(text, INKSLIP_PSTR("\xE9\xA3\x8E"))) return WeatherCondCode::kWindy;
    return WeatherCondCode::kCustom;
}

// Accepts "3", "3级" (UTF-8 or ASCII suffix), and "3-4级" (takes lower bound).
bool parseWindScaleText(const char* text, int& out) {
    if (!text || text[0] < '0' || text[0] > '9') return false;
    int v = 0;
    const char* p = text;
    while (*p >= '0' && *p <= '9') {
        v = v * 10 + (*p - '0');
        if (v > 99) return false;
        ++p;
    }
    if (v > 17) return false;
    out = v;
    return true;
}

bool readOptionalInt(FlexJson& c, int minVal, int maxVal, int& out, bool& got) {
    char val[28];
    bool isNull = false;
    if (!c.readOptionalScalarText(val, sizeof(val), isNull)) return false;
    int tmp = 0;
    if (!isNull && parseIntRange(val, minVal, maxVal, tmp)) {
        out = tmp;
        got = true;
    }
    return true;
}

bool readOptionalWind(FlexJson& c, int& out, bool& got) {
    char val[28];
    bool isNull = false;
    if (!c.readOptionalScalarText(val, sizeof(val), isNull)) return false;
    int tmp = -1;
    if (!isNull && parseWindScaleText(val, tmp)) {
        out = tmp;
        got = true;
    }
    return true;
}

void storeForecastDay(WeatherSnapshot& inout, uint8_t& count, WeatherForecastDay day,
                      uint8_t condCode, int dayPop) {
    if (day.lowC > day.highC) {
        const int8_t tmp = day.lowC;
        day.lowC = day.highC;
        day.highC = tmp;
    }
    inout.days[count] = day;
    inout.dayCondCodes[count] = condCode;
    inout.dayPopPct[count] =
        dayPop >= 0 ? static_cast<uint8_t>(dayPop) : WeatherSnapshot::kMetricUnknown;
    inout.dayLabelSlots[count] = static_cast<uint8_t>(
        count == 0u ? WeatherDaySlot::kToday
                    : (count == 1u ? WeatherDaySlot::kTomorrow : WeatherDaySlot::kDay3));
    if (count == 0u) {
        inout.minTenths = static_cast<int16_t>(day.lowC * 10);
        inout.maxTenths = static_cast<int16_t>(day.highC * 10);
    }
    ++count;
}

bool parseSeniverseNow(const char* json, WeatherSnapshot& inout) {
    if (!json) return false;
    struct Ctx {
        WeatherSnapshot* snap;
        bool gotTemp;
        bool gotCond;
    } ctx{&inout, false, false};

    auto onLoc = [](const char* lk, FlexJson& c, void* u) -> bool {
        auto* x = static_cast<Ctx*>(u);
        if (INKSLIP_PGM_STRCMP(lk, kKeyName) == 0) {
            char buf[32];
            if (!c.readString(buf, sizeof(buf))) return false;
            copyTruncUtf8(x->snap->city, sizeof(x->snap->city), buf);
            return true;
        }
        return c.skipValue();
    };
    auto onNow = [](const char* nk, FlexJson& c, void* u) -> bool {
        auto* x = static_cast<Ctx*>(u);
        char val[28];
        if (INKSLIP_PGM_STRCMP(nk, INKSLIP_PSTR("text")) == 0) {
            if (!c.readString(val, sizeof(val))) return false;
            copyTruncUtf8(x->snap->condition, sizeof(x->snap->condition), val);
            x->gotCond = val[0] != '\0';
            return true;
        }
        if (INKSLIP_PGM_STRCMP(nk, INKSLIP_PSTR("code")) == 0) {
            int code = -1;
            bool got = false;
            if (!readOptionalInt(c, 0, 99, code, got)) return false;
            if (got) {
                x->snap->condCode = static_cast<uint8_t>(mapSeniverseCode(code));
                if (x->snap->condCode != 0u) x->gotCond = true;
            }
            return true;
        }
        if (INKSLIP_PGM_STRCMP(nk, kKeyTemperature) == 0) {
            if (!c.readScalarText(val, sizeof(val))) return false;
            int16_t t = 0;
            if (!WeatherStore::parseTenths(val, t)) return false;
            x->snap->tempTenths = t;
            x->gotTemp = true;
            return true;
        }
        if (INKSLIP_PGM_STRCMP(nk, kKeyHumidity) == 0) {
            int h = 0;
            bool got = false;
            if (!readOptionalInt(c, 0, 100, h, got)) return false;
            if (got) x->snap->humidityPct = static_cast<uint8_t>(h);
            return true;
        }
        if (INKSLIP_PGM_STRCMP(nk, kKeyWindScale) == 0) {
            int ws = -1;
            bool got = false;
            if (!readOptionalWind(c, ws, got)) return false;
            if (got) x->snap->windScale = static_cast<uint8_t>(ws);
            return true;
        }
        return c.skipValue();
    };
    struct Handlers {
        FlexJson::ObjFn loc;
        FlexJson::ObjFn now;
    } h{onLoc, onNow};
    struct Wrap {
        Ctx* ctx;
        Handlers* h;
    } wrap{&ctx, &h};

    auto onResult = [](const char* rk, FlexJson& c, void* u) -> bool {
        auto* w = static_cast<Wrap*>(u);
        if (INKSLIP_PGM_STRCMP(rk, INKSLIP_PSTR("location")) == 0) return c.forEachObject(w->h->loc, w->ctx);
        if (INKSLIP_PGM_STRCMP(rk, INKSLIP_PSTR("now")) == 0) return c.forEachObject(w->h->now, w->ctx);
        return c.skipValue();
    };
    struct ArrWrap {
        Wrap* wrap;
        FlexJson::ObjFn resFn;
    } aw{&wrap, onResult};
    auto onArr = [](uint8_t idx, FlexJson& c, void* u) -> bool {
        auto* a = static_cast<ArrWrap*>(u);
        return idx == 0u ? c.forEachObject(a->resFn, a->wrap) : c.skipValue();
    };
    struct RootWrap {
        ArrWrap* aw;
        FlexJson::ArrFn arrFn;
    } rw{&aw, onArr};
    auto onRoot = [](const char* key, FlexJson& c, void* u) -> bool {
        auto* r = static_cast<RootWrap*>(u);
        return INKSLIP_PGM_STRCMP(key, kKeyResults) == 0 ? c.forEachArray(r->arrFn, r->aw)
                                                         : c.skipValue();
    };

    FlexJson cur(json);
    const bool ok = cur.forEachObject(onRoot, &rw);
    if (!ok || !ctx.gotTemp || !ctx.gotCond) return false;
    if (inout.condCode == 0u && inout.condition[0] != '\0') {
        inout.condCode = static_cast<uint8_t>(mapChineseWeatherText(inout.condition));
    }
    return true;
}

bool parseSeniverseDaily(const char* json, WeatherSnapshot& inout) {
    if (!json) return false;
    struct Ctx {
        WeatherSnapshot* snap;
        uint8_t count;
    } ctx{&inout, 0u};

    struct DayCtx {
        WeatherForecastDay day{};
        uint8_t condCode = 0u;
        bool hasLow = false;
        bool hasHigh = false;
        int dayHumi = -1;
        int dayWind = -1;
        int dayPop = -1;
    };
    auto onDayField = [](const char* dk, FlexJson& c, void* u) -> bool {
        auto* d = static_cast<DayCtx*>(u);
        char val[28];
        if (INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("text_day")) == 0) {
            if (!c.readString(val, sizeof(val))) return false;
            copyTruncUtf8(d->day.cond, sizeof(d->day.cond), val);
            return true;
        }
        if (INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("code_day")) == 0) {
            int code = -1;
            bool got = false;
            if (!readOptionalInt(c, 0, 99, code, got)) return false;
            if (got) d->condCode = static_cast<uint8_t>(mapSeniverseCode(code));
            return true;
        }
        if (INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("low")) == 0 ||
            INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("high")) == 0) {
            const bool isLow = (dk[0] == 'l');
            if (!c.readScalarText(val, sizeof(val))) return false;
            int v = 0;
            if (!parseIntRange(val, -60, 70, v)) return false;
            if (isLow) { d->day.lowC = static_cast<int8_t>(v); d->hasLow = true; }
            else { d->day.highC = static_cast<int8_t>(v); d->hasHigh = true; }
            return true;
        }
        if (INKSLIP_PGM_STRCMP(dk, kKeyHumidity) == 0) {
            bool got = false;
            return readOptionalInt(c, 0, 100, d->dayHumi, got);
        }
        if (INKSLIP_PGM_STRCMP(dk, kKeyWindScale) == 0) {
            bool got = false;
            return readOptionalWind(c, d->dayWind, got);
        }
        if (INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("precip")) == 0 ||
            INKSLIP_PGM_STRCMP(dk, kKeyPop) == 0) {
            bool got = false;
            return readOptionalInt(c, 0, 100, d->dayPop, got);
        }
        return c.skipValue();
    };
    struct DailyWrap {
        Ctx* ctx;
        FlexJson::ObjFn dayFn;
    } dw{&ctx, onDayField};
    auto onDailyItem = [](uint8_t di, FlexJson& c, void* u) -> bool {
        if (di >= 3u) return c.skipValue();
        auto* w = static_cast<DailyWrap*>(u);
        DayCtx d{};
        if (!c.forEachObject(w->dayFn, &d) || !d.hasLow || !d.hasHigh) return false;
        if (d.condCode == 0u && d.day.cond[0] != '\0') {
            d.condCode = static_cast<uint8_t>(mapChineseWeatherText(d.day.cond));
        }
        const bool first = (w->ctx->count == 0u);
        storeForecastDay(*w->ctx->snap, w->ctx->count, d.day, d.condCode, d.dayPop);
        if (first) {
            if (w->ctx->snap->humidityPct == WeatherSnapshot::kMetricUnknown && d.dayHumi >= 0) {
                w->ctx->snap->humidityPct = static_cast<uint8_t>(d.dayHumi);
            }
            if (w->ctx->snap->windScale == WeatherSnapshot::kMetricUnknown && d.dayWind >= 0) {
                w->ctx->snap->windScale = static_cast<uint8_t>(d.dayWind);
            }
        }
        return true;
    };
    struct ResWrap {
        DailyWrap* dw;
        FlexJson::ArrFn dailyFn;
    } rw{&dw, onDailyItem};
    auto onResult = [](const char* rk, FlexJson& c, void* u) -> bool {
        auto* r = static_cast<ResWrap*>(u);
        return INKSLIP_PGM_STRCMP(rk, INKSLIP_PSTR("daily")) == 0 ? c.forEachArray(r->dailyFn, r->dw)
                                                                  : c.skipValue();
    };
    struct ArrWrap {
        ResWrap* rw;
        FlexJson::ObjFn resFn;
    } aw{&rw, onResult};
    auto onArr = [](uint8_t idx, FlexJson& c, void* u) -> bool {
        auto* a = static_cast<ArrWrap*>(u);
        return idx == 0u ? c.forEachObject(a->resFn, a->rw) : c.skipValue();
    };
    struct RootWrap {
        ArrWrap* aw;
        FlexJson::ArrFn arrFn;
    } rootW{&aw, onArr};
    auto onRoot = [](const char* key, FlexJson& c, void* u) -> bool {
        auto* r = static_cast<RootWrap*>(u);
        return INKSLIP_PGM_STRCMP(key, kKeyResults) == 0 ? c.forEachArray(r->arrFn, r->aw)
                                                         : c.skipValue();
    };

    FlexJson cur(json);
    const bool ok = cur.forEachObject(onRoot, &rootW);
    if (!ok || ctx.count == 0u) return false;
    inout.forecastCount = ctx.count;
    return true;
}

bool parseAmapLive(const char* json, WeatherSnapshot& inout) {
    if (!json) return false;
    struct Ctx {
        WeatherSnapshot* snap;
        bool statusOk;
        bool gotTemp;
        bool gotCond;
    } ctx{&inout, false, false, false};

    auto onLive = [](const char* lk, FlexJson& c, void* u) -> bool {
        auto* x = static_cast<Ctx*>(u);
        char val[32];
        if (INKSLIP_PGM_STRCMP(lk, INKSLIP_PSTR("city")) == 0) {
            if (!c.readString(val, sizeof(val))) return false;
            copyTruncUtf8(x->snap->city, sizeof(x->snap->city), val);
            return true;
        }
        if (INKSLIP_PGM_STRCMP(lk, kKeyWeather) == 0) {
            if (!c.readString(val, sizeof(val))) return false;
            copyTruncUtf8(x->snap->condition, sizeof(x->snap->condition), val);
            x->snap->condCode = static_cast<uint8_t>(mapChineseWeatherText(val));
            x->gotCond = val[0] != '\0';
            return true;
        }
        const bool isTempFloat = (INKSLIP_PGM_STRCMP(lk, INKSLIP_PSTR("temperature_float")) == 0);
        if (isTempFloat || INKSLIP_PGM_STRCMP(lk, kKeyTemperature) == 0) {
            if (!c.readScalarText(val, sizeof(val))) return false;
            int16_t t = 0;
            if (WeatherStore::parseTenths(val, t) && (!x->gotTemp || isTempFloat)) {
                x->snap->tempTenths = t;
                x->gotTemp = true;
            }
            return true;
        }
        if (INKSLIP_PGM_STRCMP(lk, INKSLIP_PSTR("humidity_float")) == 0 ||
            INKSLIP_PGM_STRCMP(lk, kKeyHumidity) == 0) {
            int h = 0;
            bool got = false;
            if (!readOptionalInt(c, 0, 100, h, got)) return false;
            if (got) x->snap->humidityPct = static_cast<uint8_t>(h);
            return true;
        }
        if (INKSLIP_PGM_STRCMP(lk, INKSLIP_PSTR("windpower")) == 0) {
            int ws = -1;
            bool got = false;
            if (!readOptionalWind(c, ws, got)) return false;
            if (got) x->snap->windScale = static_cast<uint8_t>(ws);
            return true;
        }
        return c.skipValue();
    };
    struct ArrWrap {
        Ctx* ctx;
        FlexJson::ObjFn liveFn;
    } aw{&ctx, onLive};
    auto onArr = [](uint8_t idx, FlexJson& c, void* u) -> bool {
        auto* a = static_cast<ArrWrap*>(u);
        return idx == 0u ? c.forEachObject(a->liveFn, a->ctx) : c.skipValue();
    };
    struct RootWrap {
        ArrWrap* aw;
        FlexJson::ArrFn arrFn;
    } rw{&aw, onArr};
    auto onRoot = [](const char* key, FlexJson& c, void* u) -> bool {
        auto* r = static_cast<RootWrap*>(u);
        if (INKSLIP_PGM_STRCMP(key, kKeyStatus) == 0) {
            char val[8];
            if (!c.readScalarText(val, sizeof(val))) return false;
            r->aw->ctx->statusOk = (val[0] == '1' && val[1] == '\0');
            return true;
        }
        return INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("lives")) == 0 ? c.forEachArray(r->arrFn, r->aw)
                                                                   : c.skipValue();
    };

    FlexJson cur(json);
    const bool ok = cur.forEachObject(onRoot, &rw);
    return ok && ctx.statusOk && ctx.gotTemp && ctx.gotCond;
}

bool parseAmapForecast(const char* json, WeatherSnapshot& inout) {
    if (!json) return false;
    struct Ctx {
        WeatherSnapshot* snap;
        bool statusOk;
        uint8_t count;
    } ctx{&inout, false, 0u};

    struct CastCtx {
        WeatherForecastDay day{};
        bool hasLow = false;
        bool hasHigh = false;
        int dayPop = -1;
    };
    auto onCastField = [](const char* dk, FlexJson& c, void* u) -> bool {
        auto* d = static_cast<CastCtx*>(u);
        char val[28];
        if (INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("dayweather")) == 0) {
            if (!c.readString(val, sizeof(val))) return false;
            copyTruncUtf8(d->day.cond, sizeof(d->day.cond), val);
            return true;
        }
        if (INKSLIP_PGM_STRCMP(dk, kKeyPop) == 0) {
            bool got = false;
            return readOptionalInt(c, 0, 100, d->dayPop, got);
        }
        const bool isNight = (INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("nighttemp")) == 0 ||
                              INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("nighttemp_float")) == 0);
        if (isNight || INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("daytemp")) == 0 ||
            INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("daytemp_float")) == 0) {
            if (!c.readScalarText(val, sizeof(val))) return false;
            int v = 0;
            if (parseIntRange(val, -60, 70, v)) {
                if (isNight) { d->day.lowC = static_cast<int8_t>(v); d->hasLow = true; }
                else { d->day.highC = static_cast<int8_t>(v); d->hasHigh = true; }
            }
            return true;
        }
        return c.skipValue();
    };
    struct CastWrap {
        Ctx* ctx;
        FlexJson::ObjFn castFn;
    } cw{&ctx, onCastField};
    auto onCastItem = [](uint8_t ci, FlexJson& c, void* u) -> bool {
        if (ci >= 3u) return c.skipValue();
        auto* w = static_cast<CastWrap*>(u);
        CastCtx d{};
        if (!c.forEachObject(w->castFn, &d) || !d.hasLow || !d.hasHigh) return false;
        storeForecastDay(*w->ctx->snap, w->ctx->count, d.day,
                         static_cast<uint8_t>(mapChineseWeatherText(d.day.cond)), d.dayPop);
        return true;
    };
    struct FWrap {
        CastWrap* cw;
        FlexJson::ArrFn castArrFn;
    } fw{&cw, onCastItem};
    auto onForecastObj = [](const char* fk, FlexJson& c, void* u) -> bool {
        auto* f = static_cast<FWrap*>(u);
        return INKSLIP_PGM_STRCMP(fk, INKSLIP_PSTR("casts")) == 0 ? c.forEachArray(f->castArrFn, f->cw)
                                                                  : c.skipValue();
    };
    struct ArrWrap {
        FWrap* fw;
        FlexJson::ObjFn fObjFn;
    } aw{&fw, onForecastObj};
    auto onArr = [](uint8_t idx, FlexJson& c, void* u) -> bool {
        auto* a = static_cast<ArrWrap*>(u);
        return idx == 0u ? c.forEachObject(a->fObjFn, a->fw) : c.skipValue();
    };
    struct RootWrap {
        ArrWrap* aw;
        FlexJson::ArrFn arrFn;
    } rw{&aw, onArr};
    auto onRoot = [](const char* key, FlexJson& c, void* u) -> bool {
        auto* r = static_cast<RootWrap*>(u);
        if (INKSLIP_PGM_STRCMP(key, kKeyStatus) == 0) {
            char val[8];
            if (!c.readScalarText(val, sizeof(val))) return false;
            r->aw->fw->cw->ctx->statusOk = (val[0] == '1' && val[1] == '\0');
            return true;
        }
        return INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("forecasts")) == 0 ? c.forEachArray(r->arrFn, r->aw)
                                                                       : c.skipValue();
    };

    FlexJson cur(json);
    const bool ok = cur.forEachObject(onRoot, &rw);
    if (!ok || !ctx.statusOk || ctx.count == 0u) return false;
    inout.forecastCount = ctx.count;
    return true;
}

bool parseCustomHttpWeather(const char* json, uint64_t utcSec, WeatherSnapshot& out) {
    return parseWeatherJson(json, utcSec, out);
}

bool finalizeSyncedWeather(WeatherSnapshot& snap, uint64_t utcSec) {
    if (snap.windScale > 17u) snap.windScale = WeatherSnapshot::kMetricUnknown;
    for (uint8_t i = 0; i < 3u; ++i) {
        if (snap.dayPopPct[i] > 100u) snap.dayPopPct[i] = WeatherSnapshot::kMetricUnknown;
    }
    snap.magic[0] = 'R';
    snap.magic[1] = 'W';
    snap.magic[2] = 'T';
    snap.magic[3] = 'H';
    snap.version = WeatherSnapshot::kVersion;
    snap.updatedUtcSec = utcSec;
    snap.checksum = WeatherStore::computeChecksum(snap);
    return WeatherStore::validate(snap);
}

}  // namespace services
