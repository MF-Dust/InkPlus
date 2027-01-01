#include "inkapp_document.h"
#include "progmem.h"
#include "text_decoder.h"
#include "utf8.h"

#include <cstring>

namespace runtime::inkapp {
namespace {

void space(char*& p) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
}

bool hex4(char*& p, uint32_t& code) {
    code = 0;
    for (unsigned i = 0; i < 4; ++i) {
        char c = *p;
        if (c >= 'A' && c <= 'F') c += 'a' - 'A';
        if (c >= '0' && c <= '9') code = code * 16 + (c - '0');
        else if (c >= 'a' && c <= 'f') code = code * 16 + (c - 'a' + 10);
        else return false;
        ++p;
    }
    return true;
}

}  // namespace

bool Document::string(char*& p, Id node, const char* raw) {
    const Id start = used;
    if (*p != '"') return false;
    ++p;
    while (*p != '"') {
        if (static_cast<uint8_t>(*p) < 32) return false;
        char c = *p++;
        if (c == '\\') {
            c = *p;
            switch (c) {
                case '"': case '\\': case '/': break;
                case 'n': c = '\n'; break;
                case 'r': c = '\r'; break;
                case 'b': c = '\b'; break;
                case 'f': c = '\f'; break;
                case 't': c = '\t'; break;
                case 'u': {
                    uint32_t cp;
                    ++p;
                    if (!hex4(p, cp) || cp == 0 || (cp >= 0xdc00 && cp <= 0xdfff)) return false;
                    if (cp >= 0xd800 && cp <= 0xdbff) {
                        if (p[0] != '\\' || p[1] != 'u') return false;
                        p += 2;
                        uint32_t low;
                        if (!hex4(p, low) || low < 0xdc00 || low > 0xdfff) return false;
                        cp = 0x10000 + ((cp - 0xd800) << 10) + low - 0xdc00;
                    }
                    used += reader::encodeUtf8(cp, pool + used);
                    continue;
                }
                default: return false;
            }
            ++p;
        }
        pool[used++] = c;
    }
    ++p;
    pool[used++] = 0;
    nodes_[node] = (String << 12) | start;
    // Never rewind across the first overwritten source byte: prepare() must
    // not pin a partially overwritten installation. Collisions only evict hints.
    if (node <= kNodes - kHints && !(pool + start <= raw && pool + used > raw)) {
        const char* s = pool + start;
        const unsigned bucket = (static_cast<uint8_t>(*s) + 7 * (used - start)) % kHints;
        Id& hit = nodes_[kNodes - bucket];
        if (hit && !std::strcmp(s, text(hit))) {
            nodes_[node] = nodes_[hit];
            used = start;
        } else hit = node;
    }
    return true;
}

bool Document::integer(char*& p) {
    const bool negative = *p == '-';
    if (negative) { ++p; pool[used++] = '-'; }
    if (*p < '0' || *p > '9' || (*p == '0' && p[1] >= '0' && p[1] <= '9')) return false;
    const uint32_t limit = negative ? 2147483648u : UINT32_MAX;
    uint32_t n = 0;
    while (*p >= '0' && *p <= '9') {
        const unsigned digit = *p - '0';
        if (n > (limit - digit) / 10) return false;
        n = n * 10 + digit;
        pool[used++] = *p++;
    }
    // Every number is preceded by at least one discarded structural byte.
    pool[used++] = 0;
    return true;
}

int64_t Document::number(Id i) const {
    const char* p = pool + offset(i);
    const bool negative = *p == '-';
    if (negative) ++p;
    uint32_t n = 0;
    while (*p) n = n * 10 + (*p++ - '0');
    return negative ? -int64_t(n) : int64_t(n);
}

// The Flash-safe comparison also accepts page names borrowed from the RAM pool.
Document::Id Document::find(Id object, const char* key) const {
    if (kind(object) == Object) {
        for (Id i = object + 1; i < next(object); i = next(i + 1)) {
            if (INKSLIP_PGM_STRCMP(text(i), key) == 0) return i + 1;
        }
    }
    return 0;
}

Document::Id Document::count(Id container) const {
    Id n = 0;
    const Id key = kind(container) == Object ? 1 : 0;
    for (Id i = container + 1; i < next(container); i = next(i + key)) ++n;
    return n;
}

core::Status Document::parse(const core::IReadStream& source) {
    using core::ErrorCode;
    using core::Status;
    const Status full = Status::Fail(ErrorCode::kResourceExhausted);
    const uint32_t size = source.size();
    if (size > kSourceBytes) return full;
    // Compact towards the front as before. When there is room the original
    // remains intact at the back for the host to pin the installation.
    char* raw = pool + kSourceBytes - size;
    auto* bytes = reinterpret_cast<uint8_t*>(raw);
    if (!source.readExact(0, bytes, size)) return Status::Fail(ErrorCode::kIoError);
    if (std::memchr(raw, 0, size) || !gfx::isValidUtf8(raw, size)) return Status::Fail(ErrorCode::kCorrupted);
    raw[size] = 0;
    char* p = raw + (gfx::hasUtf8Bom(bytes, size) ? 3 : 0);
    auto error = [&]() { return Status::Fail(ErrorCode::kCorrupted, static_cast<Id>(p - raw + 1)); };
    space(p);
    if (*p != '{') return error();
    used = nodes_[0] = 0;
    // Borrow only unparsed nodes. Stop consulting the cache before the first
    // of these slots becomes a real node; all kNodes remain available.
    std::memset(nodes_ + kNodes + 1 - kHints, 0, kHints * sizeof(Id));
    Id stack[10];
    unsigned depth = 0;
    Id n = 1;
    for (;;) {
        if (depth && kind(stack[depth - 1]) == Object) {
            if (n > kNodes) return full;
            if (!string(p, n, raw)) return error();
            for (Id i = stack[depth - 1] + 1; i < n; i = next(i + 1)) {
                if (std::strcmp(text(i), text(n)) == 0) return error();
            }
            ++n;
            space(p);
            if (*p != ':') return error();
            ++p;
            space(p);
        }
        if (n > kNodes) return full;
        if (*p == '{' || *p == '[') {
            if (depth == 10) return full;
            const bool obj = *p++ == '{';
            stack[depth++] = n;
            nodes_[n++] = (obj ? Object : Array) << 12;
            space(p);
            if (*p != (obj ? '}' : ']')) continue;
        } else if (*p == '"') {
            if (!string(p, n++, raw)) return error();
        } else if (!std::strncmp(p, "true", 4)) {
            nodes_[n++] = (Boolean << 12) | 1;
            p += 4;
        } else if (!std::strncmp(p, "false", 5)) {
            nodes_[n++] = Boolean << 12;
            p += 5;
        } else {
            nodes_[n++] = (Integer << 12) | used;
            if (!integer(p)) return error();
        }
        space(p);
        while (depth && *p == (kind(stack[depth - 1]) == Object ? '}' : ']')) {
            nodes_[stack[--depth]] |= n;
            ++p;
            space(p);
        }
        if (!depth) return *p ? error() : Status::Ok();
        if (*p != ',') return error();
        ++p;
        space(p);
    }
}

}  // namespace runtime::inkapp
