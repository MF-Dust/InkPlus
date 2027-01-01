#include "inkapp_internal.h"

namespace runtime::inkapp {
namespace {

using Cap = Capability;
constexpr uint32_t kRead = capabilityBit(Cap::kPkgRead) | capabilityBit(Cap::kDataRead) | capabilityBit(Cap::kUserRead);
constexpr uint32_t kWrite = capabilityBit(Cap::kDataWrite) | capabilityBit(Cap::kUserWrite);

uint32_t fileGrant(const char* path, bool read) {
    Cap cap;
    if (!INKSLIP_PGM_STRNCMP(path, INKSLIP_PSTR("pkg:/"), 5) && read) { cap = Cap::kPkgRead; path += 5; }
    else if (!INKSLIP_PGM_STRNCMP(path, INKSLIP_PSTR("data:/"), 6)) { cap = read ? Cap::kDataRead : Cap::kDataWrite; path += 6; }
    else if (!INKSLIP_PGM_STRNCMP(path, INKSLIP_PSTR("user:/"), 6)) { cap = read ? Cap::kUserRead : Cap::kUserWrite; path += 6; }
    else return 0;
    if (!*path && read) return capabilityBit(cap);
    for (;;) {
        const char* begin = path;
        while (*path && *path != '/') {
            if (*path == ':' || *path == '\\' || static_cast<uint8_t>(*path) < 32 || *path == 127) return 0;
            ++path;
        }
        const size_t len = path - begin;
        if (!len || (len == 1 && *begin == '.') || (len == 2 && !std::memcmp(begin, "..", 2))) return 0;
        if (!*path) return capabilityBit(cap);
        ++path;
    }
}

bool digit(char c) { return c >= '0' && c <= '9'; }

uint32_t networkGrant(const char* origin) {
    const bool tls = !std::strncmp(origin, "https://", 8);
    if (!tls && std::strncmp(origin, "http://", 7)) return 0;
    const char* host = origin + (tls ? 8 : 7);
    const char* p = host;
    bool dot = false, numeric = false;
    do {
        const char* begin = p;
        numeric = true;
        while ((*p >= 'a' && *p <= 'z') || digit(*p) || *p == '-') {
            numeric &= digit(*p);
            ++p;
        }
        if (begin == p || p - begin > 63 || *begin == '-' || p[-1] == '-') return 0;
        if (*p != '.') break;
        dot = true;
        ++p;
    } while (true);
    if (p - host > 253 || !dot || numeric) return 0;
    if (*p == ':') {
        ++p;
        if (*p == '0') return 0;
        uint32_t port = 0;
        while (digit(*p)) {
            port = port * 10 + *p++ - '0';
            if (port > 65535) return 0;
        }
        if (!port || port == (tls ? 443u : 80u)) return 0;
    }
    return *p ? 0 : capabilityBit(tls ? Cap::kNetHttps : Cap::kNetHttp);
}

int headerIndex(const char* name) {
    char lower[20];
    const size_t len = std::strlen(name);
    if (len >= sizeof(lower)) return -1;
    for (size_t i = 0; i <= len; ++i) lower[i] = name[i] >= 'A' && name[i] <= 'Z' ? name[i] + 32 : name[i];
    static constexpr char kHeaders[] INKSLIP_PROGMEM = "accept\0content-type\0if-none-match\0if-modified-since\0";
    return lookup(kHeaders, lower);
}

}  // namespace

bool Program::origins() const {
    const Id list = find(1, INKSLIP_PSTR("origins"));
    if (kind(list) != Array) return false;
    for (Id i = list + 1; i < next(list); i = next(i)) {
        const char* origin = text(find(i, INKSLIP_PSTR("origin")));
        const Id methods = find(i, INKSLIP_PSTR("methods"));
        if (count(i) != 2 || !(networkGrant(origin) & declared_) || kind(methods) != Array || !count(methods)) return false;
        for (Id j = list + 1; j < i; j = next(j)) {
            if (!std::strcmp(text(find(j, INKSLIP_PSTR("origin"))), origin)) return false;
        }
        uint32_t seen = 0;
        for (Id j = methods + 1; j < next(methods); j = next(j)) {
            const int method = lookup(kMethodNames, text(j));
            if (method < 0 || (seen & (1u << method))) return false;
            seen |= 1u << method;
        }
    }
    return true;
}

#if defined(INKSLIP_INKAPP_GET)
const char* Program::getOrigin() const {
    const Id list = find(1, INKSLIP_PSTR("origins"));
    if (count(list) != 1) return nullptr;
    const Id methods = find(list + 1, INKSLIP_PSTR("methods"));
    if (count(methods) != 1 || std::strcmp(text(methods + 1), "GET")) return nullptr;
    return text(find(list + 1, INKSLIP_PSTR("origin")));
}
#endif

bool Program::http(Id args, Ticket ticket, Code& code) {
    const Id list = find(1, INKSLIP_PSTR("origins")), headers = find(args, INKSLIP_PSTR("headers"));
    if (!count(list) || count(args) != 5 || kind(headers) != Array || count(headers) > 4) return false;
    const Value url = value(find(args, INKSLIP_PSTR("url"))), method = value(find(args, INKSLIP_PSTR("method")));
    const Value timeout = value(find(args, INKSLIP_PSTR("timeoutMs"))), body = value(find(args, INKSLIP_PSTR("body")));
    if (!url.accepts(Str) || !method.accepts(Str) || !timeout.accepts(Num) ||
        (!body.accepts(Str) && body.type != Binary)) return false;
    const int m = method.type == Dynamic ? -1 : lookup(kMethodNames, pool + method.n);
    if ((m < 0 && method.type != Dynamic) || (m >= 0 && m <= 1 && body.len) ||
        (timeout.type != Dynamic && timeout.n < 1)) return false;
    uint32_t grant = 0;
    if (url.type == Str) {
        const char* address = pool + url.n;
        for (const char* p = address; *p; ++p) {
            if (static_cast<uint8_t>(*p) <= 32 || *p == 127 || *p == '#' || *p == '\\') return false;
        }
        for (Id i = list + 1; i < next(list); i = next(i)) {
            const char* origin = text(find(i, INKSLIP_PSTR("origin")));
            const size_t len = std::strlen(origin);
            if (std::strncmp(origin, address, len) || (address[len] && address[len] != '/' && address[len] != '?')) continue;
            const Id methods = find(i, INKSLIP_PSTR("methods"));
            for (Id j = methods + 1; j < next(methods); j = next(j)) {
                if (m < 0 || !std::strcmp(text(j), pool + method.n)) grant = networkGrant(origin);
            }
        }
        if (!grant) return false;
    }
    Header entries[4];
    unsigned seen = 0, n = 0;
    uint32_t size = url.len + body.len;
    for (Id i = headers + 1; i < next(headers); i = next(i)) {
        const Id name = find(i, INKSLIP_PSTR("name")), val = find(i, INKSLIP_PSTR("value"));
        const int index = headerIndex(text(name));
        if (count(i) != 2 || index < 0 || (seen & (1u << index)) || kind(val) != String || !plain(text(val))) return false;
        seen |= 1u << index;
        entries[n++] = {{text(name), literal(name).len}, {text(val), literal(val).len}};
        size += entries[n - 1].name.size + entries[n - 1].value.size;
    }
    if (checking_) return true;
    if (!(session_.grants & grant)) code = Code::kDenied;
    else if (size > session_.limits.requestBytes || timeout.n > session_.limits.timeoutMs) code = Code::kQuota;
    else {
        const HttpRequest req{static_cast<Method>(m), {pool + url.n, url.len}, {entries, n},
                              {reinterpret_cast<const uint8_t*>(pool + body.n), body.len}, static_cast<uint32_t>(timeout.n)};
        code = host_->httpRequest(ticket, req);
    }
    return true;
}

#if defined(INKSLIP_INKAPP_JSON)
bool Program::writePart(Id args, Ticket ticket, Code& code) {
    constexpr auto grant = capabilityBit(Cap::kDataWrite);
    if (count(args) != 5 || !(declared_ & grant) ||
        (checking_ && INKSLIP_PGM_STRCMP(text(find(1, INKSLIP_PSTR("format"))), kFormat22))) return false;
    const Value path = value(find(args, INKSLIP_PSTR("path"))), data = value(find(args, INKSLIP_PSTR("data")));
    const Value offset = value(find(args, INKSLIP_PSTR("offset"))), last = value(find(args, INKSLIP_PSTR("final")));
    const Value replace = value(find(args, INKSLIP_PSTR("replace")));
    if (!path.accepts(Str) || (!data.accepts(Str) && data.type != Binary) ||
        !offset.accepts(Num) || offset.n < 0 || !last.accepts(Bool) || !replace.accepts(Bool)) return false;
    if (path.type == Str) {
        const char* file = pool + path.n;
        if (fileGrant(file, false) != grant || std::strchr(file + 6, '/') || file[6] == ' ' ||
            file[path.len - 1] == ' ' || file[path.len - 1] == '.') return false;
    }
    if (checking_) return data.type == Dynamic || data.len;
    if (!(session_.grants & grant)) code = Code::kDenied;
    else if (path.len > session_.limits.pathBytes || uint32_t(path.len + data.len) > session_.limits.requestBytes)
        code = Code::kQuota;
    else code = host_->fsWritePart(ticket, {{pool + path.n, path.len},
        {reinterpret_cast<const uint8_t*>(pool + data.n), data.len}, static_cast<uint32_t>(offset.n),
        last.n != 0, replace.n != 0});
    return true;
}
#endif

bool Program::submit(Op op, Id args, Ticket ticket, Code& code) {
#if defined(INKSLIP_INKAPP_JSON)
    if (op == Op::kFsWritePart) return writePart(args, ticket, code);
#endif
    const auto& limits = session_.limits;
    if (op == Op::kHttpRequest) return http(args, ticket, code);
    if (op == Op::kTimerAfter) {
        const Value delay = value(find(args, INKSLIP_PSTR("delayMs")));
        if (count(args) != 1 || !(declared_ & capabilityBit(Cap::kTimer)) || !delay.accepts(Num) ||
            (delay.type != Dynamic && delay.n < 1)) return false;
        if (checking_) return true;
        if (!(session_.grants & capabilityBit(Cap::kTimer))) code = Code::kDenied;
        else if (delay.n > limits.timeoutMs) code = Code::kQuota;
        else code = host_->timerAfter(ticket, {static_cast<uint32_t>(delay.n)});
        return true;
    }
    const bool read = op == Op::kFsRead || op == Op::kFsList || op == Op::kFsStat;
    const bool move = op == Op::kFsMove;
    const unsigned expected = op == Op::kFsRead || op == Op::kFsWrite ? 3 : move || op == Op::kFsList ? 2 : 1;
    if (count(args) != expected) return false;
    uint32_t grant = declared_ & (read ? kRead : kWrite);
    const Value path = value(find(args, move ? INKSLIP_PSTR("from") : INKSLIP_PSTR("path")));
    const Value to = move ? value(find(args, INKSLIP_PSTR("to"))) : Value{};
    if (!path.accepts(Str) || (move && !to.accepts(Str))) return false;
    if (path.type == Str) grant &= fileGrant(pool + path.n, read);
    if (to.type == Str) grant &= fileGrant(pool + to.n, false);
    if (!grant) return false;
    const Value a = value(find(args, op == Op::kFsList ? INKSLIP_PSTR("cursor") :
                                    op == Op::kFsRead ? INKSLIP_PSTR("offset") : INKSLIP_PSTR("data")));
    const Value b = value(find(args, op == Op::kFsRead ? INKSLIP_PSTR("length") : INKSLIP_PSTR("replace")));
    if ((op == Op::kFsList || op == Op::kFsRead) && (!a.accepts(Num) || a.n < 0)) return false;
    if (op == Op::kFsRead && (!b.accepts(Num) || (b.type != Dynamic && b.n < 1))) return false;
    if (op == Op::kFsWrite && ((!a.accepts(Str) && a.type != Binary) || !b.accepts(Bool))) return false;
    if (checking_) return true;
    if (!(session_.grants & grant)) { code = Code::kDenied; return true; }
    if (path.len > limits.pathBytes || to.len > limits.pathBytes ||
        uint32_t(path.len + to.len + a.len) > limits.requestBytes) { code = Code::kQuota; return true; }
    const Text file{pool + path.n, path.len};
    switch (op) {
        case Op::kFsStat: code = host_->fsStat(ticket, {file}); break;
        case Op::kFsList: code = host_->fsList(ticket, {file, static_cast<uint32_t>(a.n)}); break;
        case Op::kFsRead:
            code = host_->fsRead(ticket, {file, static_cast<uint32_t>(a.n), static_cast<uint32_t>(b.n)});
            break;
        case Op::kFsWrite:
            code = host_->fsWrite(ticket, {file, {reinterpret_cast<const uint8_t*>(pool + a.n), a.len}, b.n != 0});
            break;
        case Op::kFsMkdir: code = host_->fsMkdir(ticket, {file}); break;
        case Op::kFsMove: code = host_->fsMove(ticket, {file, {pool + to.n, to.len}}); break;
        case Op::kFsRemove: code = host_->fsRemove(ticket, {file}); break;
        default: return false;
    }
    return true;
}

}  // namespace runtime::inkapp
