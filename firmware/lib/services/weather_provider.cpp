#include "weather_provider.h"

#include <cstdlib>
#include <cstring>
#include "api_codecs.h"
#include "progmem.h"

namespace services {

namespace {

constexpr uint8_t kMaxJsonDepth = 8u;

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
        if (startsWithNoCasePgm(p_, INKSLIP_PSTR("null"))) {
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
        if (startsWithNoCasePgm(p_, INKSLIP_PSTR("null"))) {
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

    template <typename Fn>
    bool forEachObject(Fn&& fn) {
        if (!consume('{')) return false;
        if (peek() == '}') {
            ++p_;
            return true;
        }
        char key[32];
        for (;;) {
            if (!readString(key, sizeof(key))) return false;
            if (!consume(':')) return false;
            if (!fn(key, *this)) return false;
            if (peek() == ',') {
                ++p_;
                continue;
            }
            return consume('}');
        }
    }

    template <typename Fn>
    bool forEachArray(Fn&& fn) {
        if (!consume('[')) return false;
        if (peek() == ']') {
            ++p_;
            return true;
        }
        uint8_t idx = 0u;
        for (;;) {
            if (!fn(idx++, *this)) return false;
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
        case WeatherSyncState::kIdle: return copyTagFromPgm(INKSLIP_PSTR("idle"));
        case WeatherSyncState::kSyncing: return copyTagFromPgm(INKSLIP_PSTR("syncing"));
        case WeatherSyncState::kOk: return copyTagFromPgm(INKSLIP_PSTR("ok"));
        case WeatherSyncState::kError: return copyTagFromPgm(INKSLIP_PSTR("error"));
    }
    return copyTagFromPgm(INKSLIP_PSTR("idle"));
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
    return copyTagFromPgm(INKSLIP_PSTR("error"));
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

// Compact PROGMEM table aligned with ClassIsland's Assets/XiaomiWeather/xiaomi_weather_status.json.
// Avoids GCC emitting a 303-entry dense CSWTCH table in ESP8266 DRAM for sparse codes 301/302.
struct XiaomiCodeEntry {
    uint16_t code;
    uint8_t cond;
    char text[20];
};

constexpr XiaomiCodeEntry kXiaomiCodes[] INKSLIP_PROGMEM = {
    {0, static_cast<uint8_t>(WeatherCondCode::kClear), "晴"},
    {1, static_cast<uint8_t>(WeatherCondCode::kCloudy), "多云"},
    {2, static_cast<uint8_t>(WeatherCondCode::kOvercast), "阴"},
    {3, static_cast<uint8_t>(WeatherCondCode::kShowers), "阵雨"},
    {4, static_cast<uint8_t>(WeatherCondCode::kStorm), "雷阵雨"},
    {5, static_cast<uint8_t>(WeatherCondCode::kStorm), "雷雨伴冰雹"},
    {6, static_cast<uint8_t>(WeatherCondCode::kSnowShowers), "雨夹雪"},
    {7, static_cast<uint8_t>(WeatherCondCode::kDrizzle), "小雨"},
    {8, static_cast<uint8_t>(WeatherCondCode::kRain), "中雨"},
    {9, static_cast<uint8_t>(WeatherCondCode::kHeavyRain), "大雨"},
    {10, static_cast<uint8_t>(WeatherCondCode::kHeavyRain), "暴雨"},
    {11, static_cast<uint8_t>(WeatherCondCode::kHeavyRain), "大暴雨"},
    {12, static_cast<uint8_t>(WeatherCondCode::kHeavyRain), "特大暴雨"},
    {13, static_cast<uint8_t>(WeatherCondCode::kSnowShowers), "阵雪"},
    {14, static_cast<uint8_t>(WeatherCondCode::kSnow), "小雪"},
    {15, static_cast<uint8_t>(WeatherCondCode::kSnow), "中雪"},
    {16, static_cast<uint8_t>(WeatherCondCode::kSnow), "大雪"},
    {17, static_cast<uint8_t>(WeatherCondCode::kSnow), "暴雪"},
    {18, static_cast<uint8_t>(WeatherCondCode::kFog), "雾"},
    {19, static_cast<uint8_t>(WeatherCondCode::kRain), "冻雨"},
    {20, static_cast<uint8_t>(WeatherCondCode::kFog), "沙尘暴"},
    {21, static_cast<uint8_t>(WeatherCondCode::kRain), "小到中雨"},
    {22, static_cast<uint8_t>(WeatherCondCode::kHeavyRain), "中到大雨"},
    {23, static_cast<uint8_t>(WeatherCondCode::kHeavyRain), "大到暴雨"},
    {24, static_cast<uint8_t>(WeatherCondCode::kHeavyRain), "暴雨到大暴雨"},
    {25, static_cast<uint8_t>(WeatherCondCode::kHeavyRain), "特大暴雨"},
    {26, static_cast<uint8_t>(WeatherCondCode::kSnow), "小到中雪"},
    {27, static_cast<uint8_t>(WeatherCondCode::kSnow), "中到大雪"},
    {28, static_cast<uint8_t>(WeatherCondCode::kSnow), "大到暴雪"},
    {29, static_cast<uint8_t>(WeatherCondCode::kFog), "浮尘"},
    {30, static_cast<uint8_t>(WeatherCondCode::kFog), "扬沙"},
    {31, static_cast<uint8_t>(WeatherCondCode::kFog), "强沙尘暴"},
    {32, static_cast<uint8_t>(WeatherCondCode::kWindy), "飑"},
    {33, static_cast<uint8_t>(WeatherCondCode::kStorm), "龙卷风"},
    {34, static_cast<uint8_t>(WeatherCondCode::kSnowShowers), "高吹雪"},
    {35, static_cast<uint8_t>(WeatherCondCode::kFog), "轻雾"},
    {53, static_cast<uint8_t>(WeatherCondCode::kFog), "霾"},
    {301, static_cast<uint8_t>(WeatherCondCode::kRain), "雨"},
    {302, static_cast<uint8_t>(WeatherCondCode::kSnow), "雪"},
};

bool lookupXiaomiCode(int code, XiaomiCodeEntry& out) {
    if (code < 0 || code > 0xFFFF) return false;
    for (size_t i = 0u; i < sizeof(kXiaomiCodes) / sizeof(kXiaomiCodes[0]); ++i) {
        XiaomiCodeEntry entry{};
        INKSLIP_PGM_MEMCPY(&entry, &kXiaomiCodes[i], sizeof(entry));
        if (entry.code == static_cast<uint16_t>(code)) {
            out = entry;
            return true;
        }
    }
    return false;
}

}  // namespace

WeatherCondCode mapXiaomiCode(int code) {
    XiaomiCodeEntry entry{};
    if (lookupXiaomiCode(code, entry)) {
        return static_cast<WeatherCondCode>(entry.cond);
    }
    return WeatherCondCode::kCustom;
}

const char* xiaomiConditionText(int code, char* out, size_t cap) {
    if (!out || cap == 0u) return "";
    XiaomiCodeEntry entry{};
    if (lookupXiaomiCode(code, entry)) {
        copyTruncUtf8(out, cap, entry.text);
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
    *this = XiaomiWeatherFilter{};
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
            if (INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("temperature")) == 0) return Node::kCurTemp;
            if (INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("humidity")) == 0) return Node::kCurHumi;
            if (INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("wind")) == 0) return Node::kCurWind;
            return Node::kIgnore;
        case Node::kCurWind:
            if (INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("speed")) == 0) return Node::kCurWindSpeed;
            return Node::kIgnore;
        case Node::kDaily:
            if (INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("temperature")) == 0) return Node::kDailyTemp;
            if (INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("weather")) == 0) return Node::kDailyWeather;
            if (INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("precipitationProbability")) == 0) return Node::kDailyPop;
            return Node::kIgnore;
        case Node::kDailyTemp:
            if (INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("value")) == 0) return Node::kDailyTempArr;
            return Node::kIgnore;
        case Node::kDailyWeather:
            if (INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("value")) == 0) return Node::kDailyWeatherArr;
            return Node::kIgnore;
        case Node::kDailyPop:
            if (INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("value")) == 0) return Node::kDailyPopArr;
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
            return INKSLIP_PGM_STRCMP(key_, INKSLIP_PSTR("weather")) == 0;
        case Node::kCurTemp:
        case Node::kCurHumi:
        case Node::kCurWindSpeed:
            return INKSLIP_PGM_STRCMP(key_, INKSLIP_PSTR("value")) == 0;
        case Node::kDailyTempItem:
            return INKSLIP_PGM_STRCMP(key_, INKSLIP_PSTR("from")) == 0 ||
                   INKSLIP_PGM_STRCMP(key_, INKSLIP_PSTR("to")) == 0;
        case Node::kDailyWeatherItem:
            return INKSLIP_PGM_STRCMP(key_, INKSLIP_PSTR("from")) == 0;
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
            if (INKSLIP_PGM_STRCMP(key_, INKSLIP_PSTR("weather")) == 0 &&
                parseIntRange(text, 0, 999, v)) {
                curWeatherCode_ = static_cast<int16_t>(v);
                hasCurWeather_ = true;
            }
            break;
        case Node::kCurTemp:
            if (INKSLIP_PGM_STRCMP(key_, INKSLIP_PSTR("value")) == 0 &&
                WeatherStore::parseTenths(text, t)) {
                curTempTenths_ = t;
                hasCurTemp_ = true;
            }
            break;
        case Node::kCurHumi:
            if (INKSLIP_PGM_STRCMP(key_, INKSLIP_PSTR("value")) == 0 &&
                parseIntRange(text, 0, 100, v)) {
                curHumiPct_ = static_cast<uint8_t>(v);
            }
            break;
        case Node::kCurWindSpeed:
            if (INKSLIP_PGM_STRCMP(key_, INKSLIP_PSTR("value")) == 0) {
                int16_t kmh10 = 0;
                if (WeatherStore::parseTenths(text, kmh10) && kmh10 >= 0) {
                    curWindScale_ = beaufortFromKmhTenths(kmh10);
                }
            }
            break;
        case Node::kDailyTempItem: {
            const uint8_t idx = arrIdx_[0];
            if (idx < 3u && WeatherStore::parseTenths(text, t)) {
                if (INKSLIP_PGM_STRCMP(key_, INKSLIP_PSTR("from")) == 0) dayFromTemp_[idx] = t;
                else if (INKSLIP_PGM_STRCMP(key_, INKSLIP_PSTR("to")) == 0) dayToTemp_[idx] = t;
            }
            break;
        }
        case Node::kDailyWeatherItem: {
            const uint8_t idx = arrIdx_[1];
            if (idx < 3u && INKSLIP_PGM_STRCMP(key_, INKSLIP_PSTR("from")) == 0 &&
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

bool XiaomiWeatherFilter::feed(char ch) {
    if (failed_) return false;
    if (bytesRead_ >= kMaxStreamBytes) {
        failed_ = true;
        return false;
    }
    ++bytesRead_;
    const unsigned char u = static_cast<unsigned char>(ch);
    const auto isWs = [](unsigned char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    };

    if (state_ == State::kInScalar) {
        if (isWs(u) || u == ',' || u == '}' || u == ']') {
            val_[valLen_] = '\0';
            if (isTrackedLeaf()) applyLeaf(val_);
            valLen_ = 0u;
            (void)closeValue();
            if (isWs(u)) return true;
            // Fall through to handle delimiter in kAfterValue.
        } else {
            if (isTrackedLeaf() && valLen_ + 1u < sizeof(val_)) {
                val_[valLen_++] = ch;
            }
            return true;
        }
    }

    if (state_ == State::kInKey || state_ == State::kInString) {
        if (u == '\0' || u < 0x20u) {
            failed_ = true;
            return false;
        }
        if (unicodeSkip_ > 0u) {
            --unicodeSkip_;
            return true;
        }
        if (inEscape_) {
            inEscape_ = false;
            if (ch == 'u') {
                unicodeSkip_ = 4u;
            } else if (state_ == State::kInString && isTrackedLeaf() && valLen_ + 1u < sizeof(val_)) {
                val_[valLen_++] = ch;
            }
            return true;
        }
        if (ch == '\\') {
            inEscape_ = true;
            return true;
        }
        if (ch == '"') {
            if (state_ == State::kInKey) {
                key_[keyLen_] = '\0';
                state_ = State::kAfterKey;
            } else {
                val_[valLen_] = '\0';
                if (isTrackedLeaf()) applyLeaf(val_);
                valLen_ = 0u;
                state_ = State::kAfterValue;
            }
            return true;
        }
        if (state_ == State::kInKey) {
            // Only collect keys for tracked parent objects.
            const Node parent = depth_ > 0u ? nodes_[depth_ - 1u] : Node::kIgnore;
            if (parent != Node::kIgnore && keyLen_ + 1u < sizeof(key_)) {
                key_[keyLen_++] = ch;
            }
        } else if (isTrackedLeaf() && valLen_ + 1u < sizeof(val_)) {
            val_[valLen_++] = ch;
        }
        return true;
    }

    if (isWs(u)) return true;

    if (state_ == State::kAfterKey) {
        if (ch != ':') {
            failed_ = true;
            return false;
        }
        expectingKey_ = false;
        state_ = State::kValueStart;
        return true;
    }

    if (state_ == State::kAfterValue) {
        if (depth_ == 0u) {
            failed_ = true;
            return false;
        }
        const uint8_t top = static_cast<uint8_t>(depth_ - 1u);
        const bool topIsArray = (arrDepthMask_[top >> 3u] & (1u << (top & 7u))) != 0u;
        if (ch == ',') {
            if (topIsArray) {
                (void)advanceArrayItem();
                expectingKey_ = false;
                state_ = State::kValueStart;
            } else {
                keyLen_ = 0u;
                key_[0] = '\0';
                expectingKey_ = true;
                state_ = State::kValueStart;
            }
            return true;
        }
        if (ch == '}' || ch == ']') {
            if (!endContainer(ch == ']')) {
                failed_ = true;
                return false;
            }
            return true;
        }
        failed_ = true;
        return false;
    }

    // State::kValueStart
    if (ch == '{' || ch == '[') {
        if (!beginContainer(ch == '[')) {
            failed_ = true;
            return false;
        }
        return true;
    }
    if (ch == '}' || ch == ']') {
        if (!endContainer(ch == ']')) {
            failed_ = true;
            return false;
        }
        return true;
    }
    if (ch == '"') {
        if (expectingKey_) {
            state_ = State::kInKey;
        } else {
            valLen_ = 0u;
            val_[0] = '\0';
            state_ = State::kInString;
        }
        return true;
    }
    if (ch == '-' || (ch >= '0' && ch <= '9') || ch == 't' || ch == 'f' || ch == 'n') {
        valLen_ = 0u;
        if (isTrackedLeaf() && valLen_ + 1u < sizeof(val_)) val_[valLen_++] = ch;
        state_ = State::kInScalar;
        return true;
    }
    failed_ = true;
    return false;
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
    *this = XiaomiCityFilter{};
}

bool XiaomiCityFilter::feed(const char* data, size_t len) {
    if (!data && len) return false;
    for (size_t i = 0u; i < len; ++i) {
        if (!feed(data[i])) return false;
    }
    return true;
}

bool XiaomiCityFilter::feed(char ch) {
    if (failed_ || bytesRead_ >= kMaxStreamBytes) {
        failed_ = true;
        return false;
    }
    ++bytesRead_;
    const unsigned char u = static_cast<unsigned char>(ch);
    const auto isWs = [](unsigned char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    };

    if (state_ == State::kInScalar) {
        if (isWs(u) || u == ',' || u == '}' || u == ']') {
            valLen_ = 0u;
            state_ = State::kAfterValue;
            if (isWs(u)) return true;
        } else {
            return true;
        }
    }

    if (state_ == State::kInKey || state_ == State::kInString) {
        if (u == '\0' || u < 0x20u) {
            failed_ = true;
            return false;
        }
        if (unicodeSkip_ > 0u) {
            --unicodeSkip_;
            return true;
        }
        if (inEscape_) {
            inEscape_ = false;
            if (ch == 'u') unicodeSkip_ = 4u;
            else if (state_ == State::kInString && depth_ == 2u && count_ < kMaxCities &&
                     valLen_ + 1u < sizeof(val_)) {
                val_[valLen_++] = ch;
            }
            return true;
        }
        if (ch == '\\') {
            inEscape_ = true;
            return true;
        }
        if (ch == '"') {
            if (state_ == State::kInKey) {
                key_[keyLen_] = '\0';
                state_ = State::kAfterKey;
            } else {
                val_[valLen_] = '\0';
                if (depth_ == 2u && count_ < kMaxCities) {
                    if (INKSLIP_PGM_STRCMP(key_, INKSLIP_PSTR("name")) == 0) {
                        copyTruncUtf8(cur_.name, sizeof(cur_.name), val_);
                    } else if (INKSLIP_PGM_STRCMP(key_, INKSLIP_PSTR("affiliation")) == 0) {
                        copyTruncUtf8(cur_.affiliation, sizeof(cur_.affiliation), val_);
                    } else if (INKSLIP_PGM_STRCMP(key_, INKSLIP_PSTR("locationKey")) == 0) {
                        copyTruncUtf8(cur_.locationKey, sizeof(cur_.locationKey), val_);
                    }
                }
                valLen_ = 0u;
                state_ = State::kAfterValue;
            }
            return true;
        }
        if (state_ == State::kInKey) {
            if (depth_ == 2u && keyLen_ + 1u < sizeof(key_)) key_[keyLen_++] = ch;
        } else if (depth_ == 2u && count_ < kMaxCities && valLen_ + 1u < sizeof(val_)) {
            val_[valLen_++] = ch;
        }
        return true;
    }

    if (isWs(u)) return true;

    if (state_ == State::kAfterKey) {
        if (ch != ':') {
            failed_ = true;
            return false;
        }
        expectingKey_ = false;
        state_ = State::kValueStart;
        return true;
    }

    if (state_ == State::kAfterValue) {
        if (depth_ == 0u) {
            failed_ = true;
            return false;
        }
        const bool topIsArray = (arrDepthMask_ & (1u << (depth_ - 1u))) != 0u;
        if (ch == ',') {
            key_[0] = '\0';
            keyLen_ = 0u;
            expectingKey_ = !topIsArray;
            state_ = State::kValueStart;
            return true;
        }
        if (ch == '}' || ch == ']') {
            const bool isArray = (ch == ']');
            if (topIsArray != isArray) {
                failed_ = true;
                return false;
            }
            if (!isArray && depth_ == 2u && count_ < kMaxCities &&
                cur_.name[0] != '\0' && cur_.locationKey[0] != '\0') {
                cities_[count_++] = cur_;
            }
            --depth_;
            key_[0] = '\0';
            keyLen_ = 0u;
            expectingKey_ = false;
            state_ = State::kAfterValue;
            return true;
        }
        failed_ = true;
        return false;
    }

    // kValueStart
    if (ch == '{' || ch == '[') {
        const bool isArray = (ch == '[');
        if (depth_ >= 8u || (depth_ == 0u && !isArray)) {
            failed_ = true;
            return false;
        }
        if (isArray) arrDepthMask_ |= static_cast<uint8_t>(1u << depth_);
        else arrDepthMask_ &= static_cast<uint8_t>(~(1u << depth_));
        ++depth_;
        if (!isArray && depth_ == 2u) cur_ = XiaomiCity{};
        key_[0] = '\0';
        keyLen_ = 0u;
        expectingKey_ = !isArray;
        state_ = State::kValueStart;
        return true;
    }
    if (ch == '}' || ch == ']') {
        if (depth_ == 0u) {
            failed_ = true;
            return false;
        }
        const bool topIsArray = (arrDepthMask_ & (1u << (depth_ - 1u))) != 0u;
        const bool isArray = (ch == ']');
        if (topIsArray != isArray) {
            failed_ = true;
            return false;
        }
        --depth_;
        expectingKey_ = false;
        state_ = State::kAfterValue;
        return true;
    }
    if (ch == '"') {
        if (expectingKey_) state_ = State::kInKey;
        else {
            valLen_ = 0u;
            val_[0] = '\0';
            state_ = State::kInString;
        }
        return true;
    }
    if (ch == '-' || (ch >= '0' && ch <= '9') || ch == 't' || ch == 'f' || ch == 'n') {
        state_ = State::kInScalar;
        return true;
    }
    failed_ = true;
    return false;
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

bool parseSeniverseNow(const char* json, WeatherSnapshot& inout) {
    if (!json) return false;
    FlexJson cur(json);
    bool gotTemp = false;
    bool gotCond = false;

    const bool ok = cur.forEachObject([&](const char* key, FlexJson& c) -> bool {
        if (INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("results")) != 0) return c.skipValue();
        return c.forEachArray([&](uint8_t idx, FlexJson& c2) -> bool {
            if (idx != 0u) return c2.skipValue();
            return c2.forEachObject([&](const char* rk, FlexJson& c3) -> bool {
                if (INKSLIP_PGM_STRCMP(rk, INKSLIP_PSTR("location")) == 0) {
                    return c3.forEachObject([&](const char* lk, FlexJson& c4) -> bool {
                        if (INKSLIP_PGM_STRCMP(lk, INKSLIP_PSTR("name")) == 0) {
                            char buf[32];
                            if (!c4.readString(buf, sizeof(buf))) return false;
                            copyTruncUtf8(inout.city, sizeof(inout.city), buf);
                            return true;
                        }
                        return c4.skipValue();
                    });
                }
                if (INKSLIP_PGM_STRCMP(rk, INKSLIP_PSTR("now")) == 0) {
                    return c3.forEachObject([&](const char* nk, FlexJson& c4) -> bool {
                        char val[28];
                        if (INKSLIP_PGM_STRCMP(nk, INKSLIP_PSTR("text")) == 0) {
                            if (!c4.readString(val, sizeof(val))) return false;
                            copyTruncUtf8(inout.condition, sizeof(inout.condition), val);
                            gotCond = val[0] != '\0';
                            return true;
                        }
                        if (INKSLIP_PGM_STRCMP(nk, INKSLIP_PSTR("code")) == 0) {
                            bool isNull = false;
                            if (!c4.readOptionalScalarText(val, sizeof(val), isNull)) return false;
                            int code = -1;
                            if (!isNull && parseIntRange(val, 0, 99, code)) {
                                inout.condCode = static_cast<uint8_t>(mapSeniverseCode(code));
                                if (inout.condCode != 0u) gotCond = true;
                            }
                            return true;
                        }
                        if (INKSLIP_PGM_STRCMP(nk, INKSLIP_PSTR("temperature")) == 0) {
                            if (!c4.readScalarText(val, sizeof(val))) return false;
                            int16_t t = 0;
                            if (!WeatherStore::parseTenths(val, t)) return false;
                            inout.tempTenths = t;
                            gotTemp = true;
                            return true;
                        }
                        if (INKSLIP_PGM_STRCMP(nk, INKSLIP_PSTR("humidity")) == 0) {
                            bool isNull = false;
                            if (!c4.readOptionalScalarText(val, sizeof(val), isNull)) return false;
                            int h = 0;
                            if (!isNull && parseIntRange(val, 0, 100, h)) {
                                inout.humidityPct = static_cast<uint8_t>(h);
                            }
                            return true;
                        }
                        if (INKSLIP_PGM_STRCMP(nk, INKSLIP_PSTR("wind_scale")) == 0) {
                            bool isNull = false;
                            if (!c4.readOptionalScalarText(val, sizeof(val), isNull)) return false;
                            int ws = -1;
                            if (!isNull && parseWindScaleText(val, ws)) {
                                inout.windScale = static_cast<uint8_t>(ws);
                            }
                            return true;
                        }
                        return c4.skipValue();
                    });
                }
                return c3.skipValue();
            });
        });
    });

    if (!ok || !gotTemp || !gotCond) return false;
    if (inout.condCode == 0u && inout.condition[0] != '\0') {
        inout.condCode = static_cast<uint8_t>(mapChineseWeatherText(inout.condition));
    }
    return true;
}

bool parseSeniverseDaily(const char* json, WeatherSnapshot& inout) {
    if (!json) return false;
    FlexJson cur(json);
    uint8_t count = 0u;

    const bool ok = cur.forEachObject([&](const char* key, FlexJson& c) -> bool {
        if (INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("results")) != 0) return c.skipValue();
        return c.forEachArray([&](uint8_t idx, FlexJson& c2) -> bool {
            if (idx != 0u) return c2.skipValue();
            return c2.forEachObject([&](const char* rk, FlexJson& c3) -> bool {
                if (INKSLIP_PGM_STRCMP(rk, INKSLIP_PSTR("daily")) != 0) return c3.skipValue();
                return c3.forEachArray([&](uint8_t di, FlexJson& c4) -> bool {
                    if (di >= 3u) return c4.skipValue();
                    WeatherForecastDay day{};
                    uint8_t condCode = 0u;
                    bool hasLow = false;
                    bool hasHigh = false;
                    int dayHumi = -1;
                    int dayWind = -1;
                    int dayPop = -1;
                    const bool dayOk = c4.forEachObject([&](const char* dk, FlexJson& c5) -> bool {
                        char val[28];
                        if (INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("text_day")) == 0) {
                            if (!c5.readString(val, sizeof(val))) return false;
                            copyTruncUtf8(day.cond, sizeof(day.cond), val);
                            return true;
                        }
                        if (INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("code_day")) == 0) {
                            bool isNull = false;
                            if (!c5.readOptionalScalarText(val, sizeof(val), isNull)) return false;
                            int code = -1;
                            if (!isNull && parseIntRange(val, 0, 99, code)) {
                                condCode = static_cast<uint8_t>(mapSeniverseCode(code));
                            }
                            return true;
                        }
                        if (INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("low")) == 0) {
                            if (!c5.readScalarText(val, sizeof(val))) return false;
                            int v = 0;
                            if (!parseIntRange(val, -60, 70, v)) return false;
                            day.lowC = static_cast<int8_t>(v);
                            hasLow = true;
                            return true;
                        }
                        if (INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("high")) == 0) {
                            if (!c5.readScalarText(val, sizeof(val))) return false;
                            int v = 0;
                            if (!parseIntRange(val, -60, 70, v)) return false;
                            day.highC = static_cast<int8_t>(v);
                            hasHigh = true;
                            return true;
                        }
                        if (INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("humidity")) == 0) {
                            bool isNull = false;
                            if (!c5.readOptionalScalarText(val, sizeof(val), isNull)) return false;
                            int h = 0;
                            if (!isNull && parseIntRange(val, 0, 100, h)) dayHumi = h;
                            return true;
                        }
                        if (INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("wind_scale")) == 0) {
                            bool isNull = false;
                            if (!c5.readOptionalScalarText(val, sizeof(val), isNull)) return false;
                            int ws = -1;
                            if (!isNull && parseWindScaleText(val, ws)) dayWind = ws;
                            return true;
                        }
                        if (INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("precip")) == 0 ||
                            INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("pop")) == 0) {
                            bool isNull = false;
                            if (!c5.readOptionalScalarText(val, sizeof(val), isNull)) return false;
                            int p = -1;
                            if (!isNull && parseIntRange(val, 0, 100, p)) dayPop = p;
                            return true;
                        }
                        return c5.skipValue();
                    });
                    if (!dayOk || !hasLow || !hasHigh) return false;
                    if (day.lowC > day.highC) {
                        const int8_t tmp = day.lowC;
                        day.lowC = day.highC;
                        day.highC = tmp;
                    }
                    if (condCode == 0u && day.cond[0] != '\0') {
                        condCode = static_cast<uint8_t>(mapChineseWeatherText(day.cond));
                    }
                    inout.days[count] = day;
                    inout.dayCondCodes[count] = condCode;
                    inout.dayPopPct[count] =
                        dayPop >= 0 ? static_cast<uint8_t>(dayPop) : WeatherSnapshot::kMetricUnknown;
                    inout.dayLabelSlots[count] = static_cast<uint8_t>(
                        count == 0u ? WeatherDaySlot::kToday
                                    : (count == 1u ? WeatherDaySlot::kTomorrow
                                                   : WeatherDaySlot::kDay3));
                    if (count == 0u) {
                        inout.minTenths = static_cast<int16_t>(day.lowC * 10);
                        inout.maxTenths = static_cast<int16_t>(day.highC * 10);
                        if (inout.humidityPct == WeatherSnapshot::kMetricUnknown && dayHumi >= 0) {
                            inout.humidityPct = static_cast<uint8_t>(dayHumi);
                        }
                        if (inout.windScale == WeatherSnapshot::kMetricUnknown && dayWind >= 0) {
                            inout.windScale = static_cast<uint8_t>(dayWind);
                        }
                    }
                    ++count;
                    return true;
                });
            });
        });
    });

    if (!ok || count == 0u) return false;
    inout.forecastCount = count;
    return true;
}

bool parseAmapLive(const char* json, WeatherSnapshot& inout) {
    if (!json) return false;
    FlexJson cur(json);
    bool statusOk = false;
    bool gotTemp = false;
    bool gotCond = false;

    const bool ok = cur.forEachObject([&](const char* key, FlexJson& c) -> bool {
        if (INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("status")) == 0) {
            char val[8];
            if (!c.readScalarText(val, sizeof(val))) return false;
            statusOk = (val[0] == '1' && val[1] == '\0');
            return true;
        }
        if (INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("lives")) != 0) return c.skipValue();
        return c.forEachArray([&](uint8_t idx, FlexJson& c2) -> bool {
            if (idx != 0u) return c2.skipValue();
            return c2.forEachObject([&](const char* lk, FlexJson& c3) -> bool {
                char val[32];
                if (INKSLIP_PGM_STRCMP(lk, INKSLIP_PSTR("city")) == 0) {
                    if (!c3.readString(val, sizeof(val))) return false;
                    copyTruncUtf8(inout.city, sizeof(inout.city), val);
                    return true;
                }
                if (INKSLIP_PGM_STRCMP(lk, INKSLIP_PSTR("weather")) == 0) {
                    if (!c3.readString(val, sizeof(val))) return false;
                    copyTruncUtf8(inout.condition, sizeof(inout.condition), val);
                    inout.condCode = static_cast<uint8_t>(mapChineseWeatherText(val));
                    gotCond = val[0] != '\0';
                    return true;
                }
                const bool isTempFloat = (INKSLIP_PGM_STRCMP(lk, INKSLIP_PSTR("temperature_float")) == 0);
                if (isTempFloat || INKSLIP_PGM_STRCMP(lk, INKSLIP_PSTR("temperature")) == 0) {
                    if (!c3.readScalarText(val, sizeof(val))) return false;
                    int16_t t = 0;
                    if (WeatherStore::parseTenths(val, t)) {
                        if (!gotTemp || isTempFloat) {
                            inout.tempTenths = t;
                            gotTemp = true;
                        }
                    }
                    return true;
                }
                if (INKSLIP_PGM_STRCMP(lk, INKSLIP_PSTR("humidity_float")) == 0 ||
                    INKSLIP_PGM_STRCMP(lk, INKSLIP_PSTR("humidity")) == 0) {
                    bool isNull = false;
                    if (!c3.readOptionalScalarText(val, sizeof(val), isNull)) return false;
                    int h = 0;
                    if (!isNull && parseIntRange(val, 0, 100, h)) {
                        inout.humidityPct = static_cast<uint8_t>(h);
                    }
                    return true;
                }
                if (INKSLIP_PGM_STRCMP(lk, INKSLIP_PSTR("windpower")) == 0) {
                    bool isNull = false;
                    if (!c3.readOptionalScalarText(val, sizeof(val), isNull)) return false;
                    int ws = -1;
                    if (!isNull && parseWindScaleText(val, ws)) {
                        inout.windScale = static_cast<uint8_t>(ws);
                    }
                    return true;
                }
                return c3.skipValue();
            });
        });
    });

    return ok && statusOk && gotTemp && gotCond;
}

bool parseAmapForecast(const char* json, WeatherSnapshot& inout) {
    if (!json) return false;
    FlexJson cur(json);
    bool statusOk = false;
    uint8_t count = 0u;

    const bool ok = cur.forEachObject([&](const char* key, FlexJson& c) -> bool {
        if (INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("status")) == 0) {
            char val[8];
            if (!c.readScalarText(val, sizeof(val))) return false;
            statusOk = (val[0] == '1' && val[1] == '\0');
            return true;
        }
        if (INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("forecasts")) != 0) return c.skipValue();
        return c.forEachArray([&](uint8_t idx, FlexJson& c2) -> bool {
            if (idx != 0u) return c2.skipValue();
            return c2.forEachObject([&](const char* fk, FlexJson& c3) -> bool {
                if (INKSLIP_PGM_STRCMP(fk, INKSLIP_PSTR("casts")) != 0) return c3.skipValue();
                return c3.forEachArray([&](uint8_t ci, FlexJson& c4) -> bool {
                    if (ci >= 3u) return c4.skipValue();
                    WeatherForecastDay day{};
                    bool hasLow = false;
                    bool hasHigh = false;
                    int dayPop = -1;
                    const bool dayOk = c4.forEachObject([&](const char* dk, FlexJson& c5) -> bool {
                        char val[28];
                        if (INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("dayweather")) == 0) {
                            if (!c5.readString(val, sizeof(val))) return false;
                            copyTruncUtf8(day.cond, sizeof(day.cond), val);
                            return true;
                        }
                        if (INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("pop")) == 0) {
                            bool isNull = false;
                            if (!c5.readOptionalScalarText(val, sizeof(val), isNull)) return false;
                            int p = -1;
                            if (!isNull && parseIntRange(val, 0, 100, p)) dayPop = p;
                            return true;
                        }
                        if (INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("nighttemp")) == 0 ||
                            INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("nighttemp_float")) == 0) {
                            if (!c5.readScalarText(val, sizeof(val))) return false;
                            int v = 0;
                            if (parseIntRange(val, -60, 70, v)) {
                                day.lowC = static_cast<int8_t>(v);
                                hasLow = true;
                            }
                            return true;
                        }
                        if (INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("daytemp")) == 0 ||
                            INKSLIP_PGM_STRCMP(dk, INKSLIP_PSTR("daytemp_float")) == 0) {
                            if (!c5.readScalarText(val, sizeof(val))) return false;
                            int v = 0;
                            if (parseIntRange(val, -60, 70, v)) {
                                day.highC = static_cast<int8_t>(v);
                                hasHigh = true;
                            }
                            return true;
                        }
                        return c5.skipValue();
                    });
                    if (!dayOk || !hasLow || !hasHigh) return false;
                    if (day.lowC > day.highC) {
                        const int8_t tmp = day.lowC;
                        day.lowC = day.highC;
                        day.highC = tmp;
                    }
                    inout.days[count] = day;
                    inout.dayCondCodes[count] = static_cast<uint8_t>(mapChineseWeatherText(day.cond));
                    inout.dayPopPct[count] =
                        dayPop >= 0 ? static_cast<uint8_t>(dayPop) : WeatherSnapshot::kMetricUnknown;
                    inout.dayLabelSlots[count] = static_cast<uint8_t>(
                        count == 0u ? WeatherDaySlot::kToday
                                    : (count == 1u ? WeatherDaySlot::kTomorrow
                                                   : WeatherDaySlot::kDay3));
                    if (count == 0u) {
                        inout.minTenths = static_cast<int16_t>(day.lowC * 10);
                        inout.maxTenths = static_cast<int16_t>(day.highC * 10);
                    }
                    ++count;
                    return true;
                });
            });
        });
    });

    if (!ok || !statusOk || count == 0u) return false;
    inout.forecastCount = count;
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
