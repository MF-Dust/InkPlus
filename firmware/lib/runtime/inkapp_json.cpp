#include "inkapp_json.h"
#include "resource_budget.h"
#include "text_decoder.h"
#include "utf8.h"

#include <cstring>

namespace runtime::inkapp {
namespace {

using core::ErrorCode;
using services::JsonKind;

struct Cursor {
    std::string_view src;

    char peek() const { return src.empty() ? '\0' : src.front(); }
    bool take(char c) {
        if (src.empty() || src.front() != c) return false;
        src.remove_prefix(1);
        return true;
    }
    void space() {
        while (take(' ') || take('\t') || take('\n') || take('\r')) {}
    }

    bool digits() {
        const size_t before = src.size();
        while (peek() >= '0' && peek() <= '9') src.remove_prefix(1);
        return src.size() != before;
    }
    bool scalar(JsonKind& kind) {
        kind = JsonKind::kBool;
        if (take('t')) return take('r') && take('u') && take('e');
        if (take('f')) return take('a') && take('l') && take('s') && take('e');
        if (take('n')) {
            kind = JsonKind::kNull;
            return take('u') && take('l') && take('l');
        }
        kind = JsonKind::kNumber;
        take('-');
        if (!take('0') && !digits()) return false;
        if (take('.') && !digits()) return false;
        if (!take('e') && !take('E')) return true;
        if (!take('+')) take('-');
        return digits();
    }

    bool hex4(uint32_t& cp) {
        cp = 0;
        for (unsigned i = 0; i < 4; ++i) {
            const char c = peek();
            if (c >= '0' && c <= '9') cp = cp * 16 + (c - '0');
            else if (c >= 'A' && c <= 'F') cp = cp * 16 + (c - 'A' + 10);
            else if (c >= 'a' && c <= 'f') cp = cp * 16 + (c - 'a' + 10);
            else return false;
            src.remove_prefix(1);
        }
        return true;
    }

    // Zero is invalid: INKAPP text cannot contain an embedded NUL.
    uint32_t escape() {
        if (src.empty()) return 0;
        const char c = src.front();
        src.remove_prefix(1);
        switch (c) {
            case '"': case '/': case '\\': return c;
            case 'b': return '\b';
            case 'f': return '\f';
            case 'n': return '\n';
            case 'r': return '\r';
            case 't': return '\t';
            case 'u': break;
            default: return 0;
        }
        uint32_t cp, low;
        if (!hex4(cp)) return 0;
        if (cp < 0xd800 || cp > 0xdfff) return cp;
        if (cp >= 0xdc00 || !take('\\') || !take('u') || !hex4(low) || low < 0xdc00 || low > 0xdfff) return 0;
        return 0x10000 + ((cp - 0xd800) << 10) + low - 0xdc00;
    }

    uint8_t character(char* bytes) {
        if (take('\\')) {
            const uint32_t cp = escape();
            return cp ? reader::encodeUtf8(cp, bytes) : 0;
        }
        const auto ch = gfx::decodeUtf8(src.data(), src.size());
        if (!ch.valid || ch.codepoint < 32) return 0;
        std::memcpy(bytes, src.data(), ch.bytesConsumed);
        src.remove_prefix(ch.bytesConsumed);
        return ch.bytesConsumed;
    }

    template <typename Emit>
    bool string(Emit emit) {
        if (!take('"')) return false;
        while (!take('"')) {
            char bytes[4];
            const auto n = character(bytes);
            if (!n) return false;
            for (unsigned i = 0; i < n; ++i) emit(bytes[i]);
        }
        return true;
    }
};

// Even an array of single digits needs 2*n + 1 bytes including delimiters.
// UINT8_MAX can therefore stand for an unreachable index.
constexpr size_t kMaxElements = (kJsonInputBytes - 1) / 2;
static_assert(kMaxElements <= UINT8_MAX);
uint8_t arrayIndex(std::string_view segment) {
    if (segment.empty() || (segment.size() > 1 && segment.front() == '0')) return UINT8_MAX;
    unsigned index = 0;
    for (char c : segment) {
        if (c < '0' || c > '9') return UINT8_MAX;
        index = index * 10 + (c - '0');
        if (index >= kMaxElements) return UINT8_MAX;
    }
    return static_cast<uint8_t>(index);
}

struct Frame {
    char close;
    bool onPath;
    bool seen;
    uint8_t skip;  // Remaining array elements before the selected one.
};

static_assert(sizeof(Frame) * kJsonDepth <= core::kActiveProfileBudget.maxStackLocalBufBytes,
              "JSON stack exceeds the local buffer limit");

ErrorCode scan(Cursor cur, const std::string_view* path, size_t count, char* out, size_t cap, JsonKind& kind) {
    Frame stack[kJsonDepth];
    size_t depth = 0;
    ErrorCode result = ErrorCode::kNotFound;
    cur.space();
    for (;;) {
        bool match = true;
        if (depth) {
            auto& parent = stack[depth - 1];
            match = parent.onPath;
            if (parent.close == '}') {
                const auto key = match ? path[depth - 1] : std::string_view{};
                size_t i = 0;
                if (!cur.string([&](char c) {
                    if (i >= key.size() || key[i] != c) match = false;
                    ++i;
                })) return ErrorCode::kCorrupted;
                match = match && i == key.size();
                if (match && parent.seen) return ErrorCode::kCorrupted;
                if (match) parent.seen = true;
                cur.space();
                if (!cur.take(':')) return ErrorCode::kCorrupted;
                cur.space();
            } else if (parent.skip) {
                --parent.skip;
                match = false;
            } else {
                parent.onPath = false;  // No later element can match this index.
            }
        }

        const bool selected = match && depth == count;
        if (cur.peek() == '{' || cur.peek() == '[') {
            if (depth == kJsonDepth) return ErrorCode::kResourceExhausted;
            if (selected) result = ErrorCode::kUnsupported;
            const bool object = cur.take('{');
            if (!object) cur.take('[');
            auto& frame = stack[depth];
            frame = {object ? '}' : ']', match && !selected, false, 0};
            if (!object && frame.onPath) frame.skip = arrayIndex(path[depth]);
            ++depth;
            cur.space();
            if (cur.peek() != frame.close) continue;
        } else {
            JsonKind type = JsonKind::kString;
            size_t n = 0;
            if (cur.peek() == '"') {
                if (!cur.string([&](char c) {
                    if (selected && n < cap) out[n++] = c;
                })) return ErrorCode::kCorrupted;
            } else {
                const auto start = cur.src;
                if (!cur.scalar(type)) return ErrorCode::kCorrupted;
                n = start.size() - cur.src.size();
                if (selected && n < cap) std::memcpy(out, start.data(), n);
            }
            if (selected) {
                kind = type;
                result = n < cap ? ErrorCode::kOk : ErrorCode::kNoSpace;
                if (n < cap) out[n] = '\0';
            }
        }

        // A match is provisional until all siblings and the document end validate.
        cur.space();
        while (depth && cur.take(stack[depth - 1].close)) {
            --depth;
            cur.space();
        }
        if (!depth) return cur.src.empty() ? result : ErrorCode::kCorrupted;
        if (!cur.take(',')) return ErrorCode::kCorrupted;
        cur.space();
    }
}

}  // namespace

core::Result<JsonKind> extractJsonField(std::string_view json, const std::string_view* path,
                                        size_t count, char* out, size_t capacity) {
    if (!out || !capacity) return ErrorCode::kInvalidArgument;
    out[0] = '\0';
    if (!path || !count) return ErrorCode::kInvalidArgument;
    if (json.size() > kJsonInputBytes || count > kJsonDepth) return ErrorCode::kResourceExhausted;
    JsonKind kind = JsonKind::kNull;
    const auto code = scan({json}, path, count, out, capacity, kind);
    if (code == ErrorCode::kOk) return kind;
    out[0] = '\0';
    return code;
}

}  // namespace runtime::inkapp
