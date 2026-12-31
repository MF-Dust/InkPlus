#include "utf8.h"

namespace gfx {

Utf8Result decodeUtf8(const char* data, size_t len) {
    if (!data || !len) return {};

    const auto lead = static_cast<uint8_t>(data[0]);
    if (lead < 0x80u) return {lead, 1, true};

    constexpr Utf8Result invalid{0xFFFDu, 1, false};
    if (lead < 0xC2u || lead > 0xF4u) return invalid;

    const uint8_t width = lead < 0xE0u ? 2 : lead < 0xF0u ? 3 : 4;
    uint32_t cp = lead & (0x7Fu >> width);
    for (uint8_t i = 1; i < width; ++i) {
        if (i >= len) return {0xFFFDu, 1, false, true};
        const auto b = static_cast<uint8_t>(data[i]);
        if ((b & 0xC0u) != 0x80u) return invalid;
        // Reject impossible prefixes immediately, even at a sample boundary.
        if (i == 1 && ((lead == 0xE0u && b < 0xA0u) ||  // Overlong
                       (lead == 0xEDu && b >= 0xA0u) || // Surrogate
                       (lead == 0xF0u && b < 0x90u) ||  // Overlong
                       (lead == 0xF4u && b >= 0x90u)))  // Above U+10FFFF
            return invalid;
        cp = (cp << 6) | (b & 0x3Fu);
    }
    return {cp, width, true};
}

bool isValidUtf8(const char* data, size_t len) {
    if (!data) return len == 0;
    for (size_t pos = 0; pos < len;) {
        const auto result = decodeUtf8(data + pos, len - pos);
        if (!result.valid) return false;
        pos += result.bytesConsumed;
    }
    return true;
}

size_t copyUtf8Truncated(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0u) return 0u;
    if (!src) {
        dst[0] = '\0';
        return 0u;
    }
    const size_t limit = cap - 1u;
    size_t pos = 0u;
    while (src[pos] != '\0') {
        const uint8_t b = static_cast<uint8_t>(src[pos]);
        size_t step = 1u;
        if (b >= 0xC2u && b <= 0xF4u) {
            const size_t width = (b < 0xE0u) ? 2u : ((b < 0xF0u) ? 3u : 4u);
            bool ok = true;
            for (size_t i = 1u; i < width; ++i) {
                if ((static_cast<uint8_t>(src[pos + i]) & 0xC0u) != 0x80u) {
                    ok = false;
                    break;
                }
            }
            if (ok) step = width;
        }
        if (pos + step > limit) break;
        for (size_t i = 0u; i < step; ++i) {
            dst[pos + i] = src[pos + i];
        }
        pos += step;
    }
    dst[pos] = '\0';
    return pos;
}

}  // namespace gfx
