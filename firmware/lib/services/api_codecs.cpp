#include "api_codecs.h"
#include "json_extract.h"
#include "resource_package.h"

namespace services {

bool jsonFindString(const char* json, const char* key, char* out, size_t cap) {
    if (!json || !key || !out || cap == 0u) return false;
    out[0] = '\0';
    const char* p = json;
    auto skipWs = [&p]() {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    };
    auto readString = [&p](char* dst, size_t dstCap) -> bool {
        if (*p != '"') return false;
        ++p;
        size_t n = 0u;
        while (*p != '"') {
            unsigned char c = static_cast<unsigned char>(*p);
            if (c == '\0' || c < 0x20u) return false;
            if (c == '\\') {
                ++p;
                const char e = *p;
                if (e == '"' || e == '\\' || e == '/') c = static_cast<unsigned char>(e);
                else return false;
            }
            if (dst) {
                if (n + 1u >= dstCap) return false;
                dst[n] = static_cast<char>(c);
            }
            ++n;
            ++p;
        }
        ++p;
        if (dst) dst[n] = '\0';
        return true;
    };

    skipWs();
    if (*p != '{') return false;
    ++p;
    skipWs();
    if (*p == '}') return false;
    bool found = false;
    for (;;) {
        skipWs();
        char k[24];
        if (!readString(k, sizeof(k))) return false;
        skipWs();
        if (*p != ':') return false;
        ++p;
        skipWs();
        bool match = true;
        {
            size_t i = 0u;
            while (key[i] != '\0' && k[i] == key[i]) ++i;
            match = (key[i] == '\0' && k[i] == '\0');
        }
        if (*p == '"') {
            if (match) {
                if (!readString(out, cap)) return false;
                found = true;
            } else if (!readString(nullptr, 0u)) {
                return false;
            }
        } else {
            if (match) return false;
            if (*p == '{' || *p == '[' || *p == '\0') return false;
            while (*p != ',' && *p != '}' && *p != '\0') ++p;
        }
        skipWs();
        if (*p == ',') {
            ++p;
            continue;
        }
        if (*p == '}') {
            ++p;
            break;
        }
        return false;
    }
    skipWs();
    return found && *p == '\0';
}

core::Status ResourcePackageValidator::validateRfntFile(const vfs::MountTable& vfs,
                                                        const char* vfsPath,
                                                        uint32_t expectedSize,
                                                        uint32_t expectedCrc) {
    if (!vfsPath || !vfsPath[0]) return core::Status::Fail(core::ErrorCode::kInvalidArgument);
    const core::VfsStat st = vfs.stat(vfsPath);
    if (!st.exists || st.isDir) return core::Status::Fail(core::ErrorCode::kNotFound);
    if (expectedSize != 0u && st.size != expectedSize) {
        return core::Status::Fail(core::ErrorCode::kCorrupted);
    }
    if (st.size < sizeof(gfx::RfntHeader)) {
        return core::Status::Fail(core::ErrorCode::kCorrupted);
    }

    gfx::RfntHeader hdr{};
    if (vfs.readAt(vfsPath, 0u, reinterpret_cast<uint8_t*>(&hdr), sizeof(hdr)) != sizeof(hdr)) {
        return core::Status::Fail(core::ErrorCode::kIoError);
    }
    if (std::memcmp(hdr.magic, "RFNT", 4) != 0 || hdr.version != 1u) {
        return core::Status::Fail(core::ErrorCode::kCorrupted);
    }
    if (hdr.pixelSize < 8u || hdr.pixelSize > 32u || hdr.lineHeight < hdr.pixelSize ||
        hdr.glyphCount == 0u) {
        return core::Status::Fail(core::ErrorCode::kCorrupted);
    }
    const uint32_t maxEntries =
        (st.size - static_cast<uint32_t>(sizeof(gfx::RfntHeader))) /
        static_cast<uint32_t>(sizeof(gfx::RfntGlyphEntry));
    if (hdr.glyphCount > maxEntries) {
        return core::Status::Fail(core::ErrorCode::kCorrupted);
    }

    auto checkEntry = [&](uint32_t idx, gfx::RfntGlyphEntry& out) -> core::Status {
        const uint32_t off = static_cast<uint32_t>(sizeof(gfx::RfntHeader)) +
                             idx * static_cast<uint32_t>(sizeof(gfx::RfntGlyphEntry));
        if (vfs.readAt(vfsPath, off, reinterpret_cast<uint8_t*>(&out), sizeof(out)) != sizeof(out)) {
            return core::Status::Fail(core::ErrorCode::kIoError);
        }
        const size_t bmpBytes = ((static_cast<size_t>(out.width) + 7u) / 8u) * out.height;
        if (bmpBytes > st.size || out.bitmapOffset > st.size - bmpBytes) {
            return core::Status::Fail(core::ErrorCode::kCorrupted);
        }
        return core::Status::Ok();
    };

    gfx::RfntGlyphEntry first{};
    gfx::RfntGlyphEntry last{};
    core::Status eSt = checkEntry(0u, first);
    if (!eSt.ok()) return eSt;
    eSt = checkEntry(hdr.glyphCount - 1u, last);
    if (!eSt.ok()) return eSt;
    if (hdr.glyphCount > 1u && first.codepoint >= last.codepoint) {
        return core::Status::Fail(core::ErrorCode::kCorrupted);
    }

    if (expectedCrc != 0u) {
        uint8_t buf[256];
        uint32_t hash = 2166136261u;
        uint32_t off = 0u;
        while (off < st.size) {
            const size_t want = (st.size - off) < sizeof(buf) ? (st.size - off) : sizeof(buf);
            const size_t got = vfs.readAt(vfsPath, off, buf, want);
            if (got == 0u) return core::Status::Fail(core::ErrorCode::kIoError);
            for (size_t i = 0; i < got; ++i) {
                hash ^= buf[i];
                hash *= 16777619u;
            }
            off += static_cast<uint32_t>(got);
        }
        if (hash != expectedCrc) {
            return core::Status::Fail(core::ErrorCode::kCorrupted);
        }
    }
    return core::Status::Ok();
}

bool parseRssJson(const char* json, RssConfig& cfg) {
    json_detail::Cursor cur(json);
    if (!cur.consume('{')) return false;
    char name[16], relay[sizeof(cfg.relay)], key[sizeof(cfg.key)];
    key[0] = 0;
    uint8_t seen = 0;
    std::memset(cfg.feeds, 0, sizeof(cfg.feeds));
    do {
        if (!cur.readString(name, sizeof(name)) || !cur.consume(':')) return false;
        if (!INKSLIP_PGM_STRCMP(name, api::kModelRssSubscriptionsRelay)) {
            if ((seen & 1) || !cur.readString(relay, sizeof(relay))) return false;
            seen |= 1;
        } else if (!INKSLIP_PGM_STRCMP(name, api::kModelRssSubscriptionsFeeds)) {
            if ((seen & 2) || !cur.readString(cfg.feeds, sizeof(cfg.feeds))) return false;
            seen |= 2;
        } else if (!INKSLIP_PGM_STRCMP(name, api::kModelRssSubscriptionsKey)) {
            if ((seen & 4) || !cur.readString(key, sizeof(key))) return false;
            seen |= 4;
        } else return false;
    } while (cur.consume(','));
    if ((seen & 3) != 3 || !cur.consume('}') || !cur.atEnd()) return false;
    if (*key || !*relay || std::strcmp(relay, cfg.relay)) std::strncpy(cfg.key, key, sizeof(cfg.key));
    std::strncpy(cfg.relay, relay, sizeof(cfg.relay));
    return cfg.valid();
}

bool parseMemoSlipJson(const char* json, MemoSlip& out) {
    out.clear();
    if (!json) return false;
    json_detail::Cursor cur(json);
    if (!cur.consume('{')) return false;
    cur.skipWs();
    if (cur.peek() == '}') {
        (void)cur.consume('}');
        return cur.atEnd();
    }

    char key[24];
    for (;;) {
        if (!cur.readString(key, sizeof(key))) return false;
        if (!cur.consume(':')) return false;

        if (INKSLIP_PGM_STRCMP(key, api::kModelMemoSlipTitle) == 0) {
            if (!cur.readString(out.title, sizeof(out.title))) return false;
        } else if (INKSLIP_PGM_STRCMP(key, api::kModelMemoSlipBody) == 0) {
            if (!cur.readString(out.body, sizeof(out.body))) return false;
        } else if (INKSLIP_PGM_STRCMP(key, api::kModelMemoSlipQrPayload) == 0) {
            if (!cur.readString(out.qrPayload, sizeof(out.qrPayload))) return false;
        } else {
            return false;
        }

        cur.skipWs();
        if (cur.peek() == ',') {
            (void)cur.consume(',');
            continue;
        }
        if (cur.peek() == '}') {
            (void)cur.consume('}');
            break;
        }
        return false;
    }
    return cur.atEnd();
}

bool parseWeatherJson(const char* json, uint64_t fallbackUtcSec, WeatherSnapshot& out) {
    out = WeatherSnapshot::empty();
    out.humidityPct = 0xFFu;
    out.updatedUtcSec = fallbackUtcSec;
    if (!json) return false;

    json_detail::Cursor cur(json);
    if (!cur.consume('{')) return false;
    cur.skipWs();
    if (cur.peek() == '}') return false;

    bool hasTemp = false;
    char key[24];
    for (;;) {
        if (!cur.readString(key, sizeof(key))) return false;
        if (!cur.consume(':')) return false;

        if (INKSLIP_PGM_STRCMP(key, api::kModelWeatherPayloadCity) == 0) {
            if (!cur.readString(out.city, sizeof(out.city))) return false;
        } else if (INKSLIP_PGM_STRCMP(key, api::kModelWeatherPayloadCondition) == 0) {
            if (!cur.readString(out.condition, sizeof(out.condition))) return false;
        } else if (INKSLIP_PGM_STRCMP(key, api::kModelWeatherPayloadCondCode) == 0) {
            uint32_t c = 0;
            if (!cur.readUint32(c) || c >= static_cast<uint32_t>(WeatherCondCode::kCount)) return false;
            out.condCode = static_cast<uint8_t>(c);
        } else if (INKSLIP_PGM_STRCMP(key, api::kModelWeatherPayloadTempTenths) == 0) {
            int32_t t = 0;
            if (!cur.readInt32(t) || t < -600 || t > 700) return false;
            out.tempTenths = static_cast<int16_t>(t);
            hasTemp = true;
        } else if (INKSLIP_PGM_STRCMP(key, api::kModelWeatherPayloadMinTenths) == 0) {
            int32_t t = 0;
            if (!cur.readInt32(t) || t < -600 || t > 700) return false;
            out.minTenths = static_cast<int16_t>(t);
        } else if (INKSLIP_PGM_STRCMP(key, api::kModelWeatherPayloadMaxTenths) == 0) {
            int32_t t = 0;
            if (!cur.readInt32(t) || t < -600 || t > 700) return false;
            out.maxTenths = static_cast<int16_t>(t);
        } else if (INKSLIP_PGM_STRCMP(key, api::kModelWeatherPayloadHumidityPct) == 0) {
            uint32_t h = 0;
            if (!cur.readUint32(h) || (h > 100u && h != 0xFFu)) return false;
            out.humidityPct = static_cast<uint8_t>(h);
        } else if (INKSLIP_PGM_STRCMP(key, api::kModelWeatherPayloadWindScale) == 0) {
            uint32_t ws = 0;
            if (!cur.readUint32(ws) || (ws > 17u && ws != 0xFFu)) return false;
            out.windScale = static_cast<uint8_t>(ws);
        } else if (INKSLIP_PGM_STRCMP(key, api::kModelWeatherPayloadUpdatedUtcSec) == 0) {
            uint64_t u = 0u;
            if (!cur.readUint64(u)) return false;
            if (u != 0u && (u < telemetry::kMinUnixSec || u > telemetry::kMaxUnixSec)) return false;
            out.updatedUtcSec = u;
        } else if (INKSLIP_PGM_STRCMP(key, api::kModelWeatherPayloadDays) == 0) {
            if (!cur.consume('[')) return false;
            cur.skipWs();
            out.forecastCount = 0u;
            if (cur.peek() == ']') {
                (void)cur.consume(']');
            } else {
                for (;;) {
                    if (out.forecastCount >= 3u) return false;
                    if (!cur.consume('{')) return false;
                    WeatherForecastDay& day = out.days[out.forecastCount];
                    uint8_t& dCond = out.dayCondCodes[out.forecastCount];
                    uint8_t& dSlot = out.dayLabelSlots[out.forecastCount];
                    uint8_t& dPop = out.dayPopPct[out.forecastCount];
                    bool hasLow = false;
                    bool hasHigh = false;
                    cur.skipWs();
                    if (cur.peek() == '}') return false;
                    for (;;) {
                        if (!cur.readString(key, sizeof(key))) return false;
                        if (!cur.consume(':')) return false;
                        if (INKSLIP_PGM_STRCMP(key, api::kModelWeatherDayLabel) == 0) {
                            if (!cur.readString(day.label, sizeof(day.label))) return false;
                        } else if (INKSLIP_PGM_STRCMP(key, api::kModelWeatherDayCond) == 0) {
                            if (!cur.readString(day.cond, sizeof(day.cond))) return false;
                        } else if (INKSLIP_PGM_STRCMP(key, api::kModelWeatherDayLowC) == 0) {
                            int32_t v = 0;
                            if (!cur.readInt32(v) || v < -60 || v > 70) return false;
                            day.lowC = static_cast<int8_t>(v);
                            hasLow = true;
                        } else if (INKSLIP_PGM_STRCMP(key, api::kModelWeatherDayHighC) == 0) {
                            int32_t v = 0;
                            if (!cur.readInt32(v) || v < -60 || v > 70) return false;
                            day.highC = static_cast<int8_t>(v);
                            hasHigh = true;
                        } else if (INKSLIP_PGM_STRCMP(key, api::kModelWeatherDayCondCode) == 0) {
                            uint32_t c = 0;
                            if (!cur.readUint32(c) || c >= static_cast<uint32_t>(WeatherCondCode::kCount)) return false;
                            dCond = static_cast<uint8_t>(c);
                        } else if (INKSLIP_PGM_STRCMP(key, api::kModelWeatherDayLabelSlot) == 0) {
                            uint32_t s = 0;
                            if (!cur.readUint32(s) || s >= static_cast<uint32_t>(WeatherDaySlot::kCount)) return false;
                            dSlot = static_cast<uint8_t>(s);
                        } else if (INKSLIP_PGM_STRCMP(key, api::kModelWeatherDayPopPct) == 0) {
                            uint32_t p = 0;
                            if (!cur.readUint32(p) || (p > 100u && p != 0xFFu)) return false;
                            dPop = static_cast<uint8_t>(p);
                        } else {
                            return false;
                        }
                        cur.skipWs();
                        if (cur.peek() == ',') {
                            (void)cur.consume(',');
                            continue;
                        }
                        if (cur.peek() == '}') {
                            (void)cur.consume('}');
                            break;
                        }
                        return false;
                    }
                    if (!hasLow || !hasHigh) return false;
                    ++out.forecastCount;
                    cur.skipWs();
                    if (cur.peek() == ',') {
                        (void)cur.consume(',');
                        continue;
                    }
                    if (cur.peek() == ']') {
                        (void)cur.consume(']');
                        break;
                    }
                    return false;
                }
            }
        } else {
            return false;
        }

        cur.skipWs();
        if (cur.peek() == ',') {
            (void)cur.consume(',');
            continue;
        }
        if (cur.peek() == '}') {
            (void)cur.consume('}');
            break;
        }
        return false;
    }

    if (!cur.atEnd() || !hasTemp || !out.hasData()) return false;
    out.checksum = WeatherStore::computeChecksum(out);
    return WeatherStore::validate(out);
}

}  // namespace services
