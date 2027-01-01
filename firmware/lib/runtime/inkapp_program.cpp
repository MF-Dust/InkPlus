#include "inkapp_internal.h"
#include "inkapp_json.h"
#include "resource_budget.h"
#include "utf8.h"

#include <cstdio>

namespace runtime::inkapp {
namespace {

constexpr char kReservedNames[] INKSLIP_PROGMEM = "page\0has\0limit\0reply\0";
constexpr char kEventNames[] INKSLIP_PROGMEM = "start\0prev\0next\0ok\0";
constexpr char kComparisons[] INKSLIP_PROGMEM = "eq\0ne\0lt\0le\0gt\0ge\0";

bool validId(const char* s) {
    bool dot = false;
    for (;;) {
        if (*s < 'a' || *s > 'z') return false;
        while ((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '-') ++s;
        if (!*s) return dot;
        if (*s++ != '.') return false;
        dot = true;
    }
}

bool version(const char* s) {
    for (unsigned i = 0; i < 3; ++i) {
        if (i && *s++ != '.') return false;
        if (*s < '0' || *s > '9') return false;
        while (*s >= '0' && *s <= '9') ++s;
    }
    return !*s;
}

}  // namespace

void Program::close() {
    page_ = pendingCount_ = 0;
    reply_ = nullptr;
    if (host_) host_->close();
    host_ = nullptr;
}

Program::Effect Program::fail(core::ErrorCode error) {
    status_ = core::Status::Fail(error, step_);
    close();
    return Effect::kError;
}

core::Status Program::load(const core::IReadStream& source, IHost* host) {
    return prepare(source, host, 0) ? start() : status_;
}

core::Status Program::prepare(const core::IReadStream& source, IHost* host, uint32_t offer,
                              Installation* install) {
    close();
    host_ = host;
    event_ = step_ = 0;
    failures_ = sequence_ = 0;
    status_ = parse(source);
    if (!status_) { close(); return status_; }
    session_ = host ? host->info() : Session{};
    session_.grants |= offer;
    auto& l = session_.limits;
    if (!host) {
        l.sourceBytes = kSourceBytes;
        l.stateBytes = sizeof(Program);
        l.pages = 16;
        l.lines = 4;
        l.stepsPerEvent = 32;
    }
    if (l.sourceBytes > kMaxBytes) l.sourceBytes = kMaxBytes;
    if (l.stateBytes > sizeof(Program)) l.stateBytes = sizeof(Program);
    if (l.pages > 16) l.pages = 16;
    if (l.lines > 4) l.lines = 4;
    if (l.stepsPerEvent > 32) l.stepsPerEvent = 32;
    if (l.pending > kPending) l.pending = kPending;
    if (l.responseBytes > kJsonInputBytes) l.responseBytes = kJsonInputBytes;
    constexpr auto data = capabilityBit(Capability::kDataRead) | capabilityBit(Capability::kDataWrite);
    if (install) {
        install->bytes = nullptr;
#if defined(INKSLIP_INKAPP_JSON)
        if (install->partScratch && !INKSLIP_PGM_STRCMP(text(find(1, INKSLIP_PSTR("format"))), kFormat22)) {
            install->scratch = install->partScratch;
            if (l.dataBytes) l.dataBytes = install->partQuota;
        }
#endif
        const size_t pathBytes = std::strlen(install->path) + 1;
        const size_t total = pathBytes + source.size() + install->scratch;
        // Keep room for a full reply plus its code after reserving the snapshot.
        if (used + total + l.responseBytes + 16 > sizeof(pool)) {
            session_.grants &= ~data;
            l.dataBytes = 0;
        } else {
            install->size = pathBytes + source.size();
        }
    }
    checking_ = true;
    if ((host && !session_.id) || !validate()) {
        fail(status_.ok() ? core::ErrorCode::kCorrupted : status_.code);
    } else if (source.size() > l.sourceBytes || l.stateBytes < sizeof(Program)) {
        fail(core::ErrorCode::kResourceExhausted);
    } else if (install && (session_.grants & data)) {
        install->bytes = reinterpret_cast<uint8_t*>(pool + used);
        const size_t pathBytes = install->size - source.size();
        std::memcpy(install->bytes, install->path, pathBytes);
        std::memmove(install->bytes + pathBytes, pool + kSourceBytes - source.size(), source.size());
        used += install->size + install->scratch;
    }
    return status_;
}

core::Status Program::start() {
    if (!prepared()) return core::Status::Fail(core::ErrorCode::kInvalidArgument);
    const Session granted = host_ ? host_->info() : Session{};
    session_.grants &= granted.grants;
    if (granted.id != session_.id || (required_ & ~session_.grants)) {
        fail(core::ErrorCode::kCancelled);
    } else {
        checking_ = false;
        dispatch(find(handlers_, INKSLIP_PSTR("start")));
    }
    return status_;
}

bool Program::capabilities(Id list, uint32_t& mask) const {
    if (kind(list) != Array) return false;
    for (Id i = list + 1; i < next(list); i = next(i)) {
        const int index = lookup(kCapabilityNames, text(i));
        if (index < 0 || (mask & (1u << index))) return false;
        mask |= 1u << index;
    }
    return true;
}

bool Program::validate() {
    using core::ErrorCode;
    variables_ = find(1, INKSLIP_PSTR("vars"));
    pages_ = find(1, INKSLIP_PSTR("pages"));
    handlers_ = find(1, INKSLIP_PSTR("on"));
    const Id minimum = find(1, INKSLIP_PSTR("minimum"));
    const char* name = text(find(1, INKSLIP_PSTR("name")));
    if (count(1) != 12 || !validId(text(find(1, INKSLIP_PSTR("id")))) || !*name || !plain(name) ||
        !version(text(find(1, INKSLIP_PSTR("version")))) || kind(variables_) != Object || kind(pages_) != Object ||
        kind(handlers_) != Object || kind(minimum) != Object) return false;
    const char* format = text(find(1, INKSLIP_PSTR("format")));
    bool supported = !INKSLIP_PGM_STRCMP(format, kFormat);
#if defined(INKSLIP_INKAPP_JSON)
    supported |= !INKSLIP_PGM_STRCMP(format, kFormat21) || !INKSLIP_PGM_STRCMP(format, kFormat22);
#endif
    if (!supported) {
        status_ = core::Status::Fail(ErrorCode::kUnsupported);
        return false;
    }
    declared_ = 0;
    if (!capabilities(find(1, INKSLIP_PSTR("requires")), declared_)) return false;
    required_ = declared_;
    if (!capabilities(find(1, INKSLIP_PSTR("optional")), declared_) || !origins()) return false;
    session_.grants &= declared_;
    const auto& limits = session_.limits;
    bool fits = count(pages_) <= limits.pages;
    for (Id i = minimum + 1; i < next(minimum); i = next(i + 1)) {
        const int field = lookup(kLimitNames, text(i));
        if (field < 0 || kind(i + 1) != Integer || number(i + 1) < 0) return false;
        if (number(i + 1) > limitAt(limits, field)) fits = false;
    }
    if (count(variables_) > kVars) { status_ = core::Status::Fail(ErrorCode::kResourceExhausted); return false; }
    unsigned index = 0;
    for (Id i = variables_ + 1; i < next(variables_); i = next(i + 1)) {
        if (!identifier(text(i)) || lookup(kReservedNames, text(i)) >= 0) return false;
        const Value v = literal(i + 1);
        if (!v.type || v.n > INT32_MAX) return false;
        vars_[index++] = v;
    }
    page_ = find(pages_, text(find(1, INKSLIP_PSTR("start"))));
    if (!page_) return false;
    for (Id i = pages_ + 1; i < next(pages_); i = next(i + 1)) {
        const Id lines = i + 1;
        if (!identifier(text(i)) || kind(lines) != Array || !count(lines)) return false;
        if (count(lines) > limits.lines) fits = false;
        for (Id j = lines + 1; j < next(lines); j = next(j)) {
            if (kind(j) != String || !line(j, nullptr, 0)) return false;
        }
    }
    for (Id i = handlers_ + 1; i < next(handlers_); i = next(i + 1)) {
        event_ = i;
        const char* key = text(i);
        if (lookup(kEventNames, key) < 0 &&
            ((INKSLIP_PGM_STRNCMP(key, INKSLIP_PSTR("done:"), 5) &&
              INKSLIP_PGM_STRNCMP(key, INKSLIP_PSTR("fail:"), 5)) || !identifier(key + 5))) return false;
        if (kind(i + 1) != Array) return false;
        if (count(i + 1) > limits.stepsPerEvent) fits = false;
        step_ = 0;
        for (Id j = i + 2; j < next(i + 1); j = next(j)) {
            ++step_;
            bool stop = false;
            if (!step(j, stop)) return false;
        }
    }
    event_ = step_ = 0;
    if (!checkLabels()) return false;
    if (required_ & ~session_.grants) status_ = core::Status::Fail(ErrorCode::kUnsupported);
    else if (!fits) status_ = core::Status::Fail(ErrorCode::kResourceExhausted);
    return status_.ok();
}

int Program::variable(const char* name, size_t length) const {
    int index = 0;
    for (Id i = variables_ + 1; i < next(variables_); i = next(i + 1), ++index) {
        if (!std::strncmp(name, text(i), length) && text(i)[length] == 0) return index;
    }
    return -1;
}

Program::Value Program::literal(Id i) const {
    if (kind(i) == Integer) return {number(i), 0, Num};
    if (kind(i) == Boolean) return {offset(i), 0, Bool};
    if (kind(i) == String) return {offset(i), static_cast<Id>(std::strlen(text(i))), Str};
    return {};
}

Program::Value Program::value(Id i) const {
    const char* s = text(i);
    if (*s != '$') return literal(i);
    ++s;
    if (*s == '$') return {offset(i) + 1, static_cast<Id>(std::strlen(s)), Str};
    const int index = variable(s, std::strlen(s));
    if (index >= 0) return checking_ ? Value{0, 0, Dynamic} : vars_[index];
    if (!INKSLIP_PGM_STRCMP(s, INKSLIP_PSTR("page"))) return literal(page_ - 1);
    if (!INKSLIP_PGM_STRNCMP(s, INKSLIP_PSTR("has."), 4)) {
        const int cap = lookup(kCapabilityNames, s + 4);
        if (cap >= 0 && (declared_ & (1u << cap))) return {!!(session_.grants & (1u << cap)), 0, Bool};
    } else if (!INKSLIP_PGM_STRNCMP(s, INKSLIP_PSTR("limit."), 6)) {
        const int field = lookup(kLimitNames, s + 6);
        if (field >= 0) return {limitAt(session_.limits, field), 0, Num};
    } else if (!INKSLIP_PGM_STRNCMP(s, INKSLIP_PSTR("reply."), 6) && std::strchr(text(event_), ':')) {
        const int index = lookup(kReplyNames, s + 6);
        const auto field = static_cast<ReplyField>(index);
        if (index < 0 || field == ReplyField::kTicket || field == ReplyField::kHeaders) return {};
        if (checking_) return {0, 0, Dynamic};
        if (!reply_) return {};
        switch (field) {
            case ReplyField::kCode: return reply_->code;
            case ReplyField::kStatus: return {reply_->status, 0, Num};
            case ReplyField::kData: return reply_->data;
            case ReplyField::kName: return reply_->name;
            case ReplyField::kDirectory: return {reply_->directory, 0, Bool};
            case ReplyField::kSize: return {reply_->size, 0, Num};
            case ReplyField::kNext: return {reply_->next, 0, Num};
            default: return {};
        }
    }
    return {};
}

bool Program::condition(Id when, bool& match) const {
    if (kind(when) != Array || count(when) != 3) return false;
    const Id op = next(when + 1);
    const int cmp = lookup(kComparisons, text(op));
    const Value a = value(when + 1), b = value(next(op));
    if ((kind(when + 1) == Integer && a.n > INT32_MAX) || (kind(next(op)) == Integer && b.n > INT32_MAX)) return false;
    if (cmp < 0 || !a.type || !b.type || (cmp > 1 && (!a.accepts(Num) || !b.accepts(Num)))) return false;
    if (a.type == Dynamic || b.type == Dynamic) return true;
    if (a.type != b.type) return false;
    if (a.type == Str || a.type == Binary) {
        const bool equal = a.len == b.len && !std::memcmp(pool + a.n, pool + b.n, a.len);
        match = cmp == 0 ? equal : !equal;
    } else {
        switch (cmp) {
            case 0: match = a.n == b.n; break;
            case 1: match = a.n != b.n; break;
            case 2: match = a.n < b.n; break;
            case 3: match = a.n <= b.n; break;
            case 4: match = a.n > b.n; break;
            case 5: match = a.n >= b.n; break;
        }
    }
    return true;
}

#if defined(INKSLIP_INKAPP_JSON)
bool Program::jsonGet(Id instruction) {
    if (checking_ && (!INKSLIP_PGM_STRCMP(text(find(1, INKSLIP_PSTR("format"))), kFormat) ||
                      INKSLIP_PGM_STRNCMP(text(event_), INKSLIP_PSTR("done:"), 5))) return false;
    const char* name = text(find(instruction, INKSLIP_PSTR("var")));
    const int index = variable(name, std::strlen(name));
    const Id path = find(instruction, INKSLIP_PSTR("path"));
    if (index < 0 || kind(path) != Array) return false;
    static_assert(kJsonPathSegments <= kJsonDepth);
    std::string_view keys[kJsonPathSegments];
    static_assert(sizeof(keys) <= core::kActiveProfileBudget.maxStackLocalBufBytes);
    unsigned n = 0;
    for (Id i = path + 1; i < next(path); ++i) {
        if (n == kJsonPathSegments || kind(i) != String) return false;
        keys[n++] = text(i);
    }
    if (!n || checking_) return n != 0;

    // Keep the entire reply intact for later instructions and aliases. Only
    // publish a new pool offset after the scanner validates the full document.
    const auto& data = reply_->data;
    const Id dst = reply_->end;
    if (dst == sizeof(pool)) {
        status_ = core::Status::Fail(core::ErrorCode::kResourceExhausted);
        return false;
    }
    const auto result = extractJsonField({pool + data.n, data.len}, keys, n, pool + dst, sizeof(pool) - dst);
    if (!result) {
        status_ = core::Status::Fail(result.error() == core::ErrorCode::kNoSpace ?
                                     core::ErrorCode::kResourceExhausted : result.error());
        return false;
    }
    const Id length = std::strlen(pool + dst);
    reply_->end = dst + length + 1;
    vars_[index] = {dst, length, Str};
    dirtyVars_ |= 1u << index;
    return true;
}
#endif

bool Program::step(Id instruction, bool& stop) {
    const Id when = find(instruction, INKSLIP_PSTR("when"));
    bool match = true;
    if (when && !condition(when, match)) return false;
    if (!checking_ && !match) return true;
    const int opIndex = lookup(kOpNames, text(find(instruction, INKSLIP_PSTR("op"))));
    if (opIndex < 0) return false;
    const auto op = static_cast<Op>(opIndex);
    const unsigned fields = count(instruction) - 1 - !!when;
#if defined(INKSLIP_INKAPP_JSON)
    if (op == Op::kJsonGet) return fields == 2 && jsonGet(instruction);
#endif
    if (op == Op::kExit) {
        if (!checking_) { stop = true; close(); }
        return fields == 0;
    }
    if (op == Op::kGoto) {
        const Id target = find(pages_, text(find(instruction, INKSLIP_PSTR("page"))));
        if (fields != 1 || !target) return false;
        if (!checking_) { stop = true; changed_ |= page_ != target; page_ = target; }
        return true;
    }
    if (op != Op::kSet && op != Op::kAdd && op != Op::kUtf8) {
        const Id label = find(instruction, INKSLIP_PSTR("as"));
        if (!identifier(text(label))) return false;
        if (op == Op::kCancel) {
            if (!checking_ && host_) {
                for (unsigned i = 0; i < pendingCount_; ++i) {
                    const auto& p = pending_[i];
                    if (p.code == Code::kOk && !std::strcmp(text(p.label), text(label)))
                        host_->cancel({session_.id, p.sequence});
                }
            }
            return fields == 1 && completion(text(label), true);
        }
        return fields == 2 && request(op, label, find(instruction, INKSLIP_PSTR("args")));
    }
    const char* name = text(find(instruction, INKSLIP_PSTR("var")));
    const int index = variable(name, std::strlen(name));
    if (fields != 2 || index < 0) return false;
    const Id arg = find(instruction, INKSLIP_PSTR("value"));
    Value v = value(arg);
    if (!v.type || (kind(arg) == Integer && v.n > INT32_MAX)) return false;
    Value& dest = vars_[index];
    if (op == Op::kAdd) {
        if (!v.accepts(Num) || v.n > INT32_MAX) return false;
        if (!checking_) {
            if (dest.type != Num || dest.n > INT32_MAX) return false;
            v.n += dest.n;
            if (v.n < INT32_MIN || v.n > INT32_MAX) return false;
        }
    } else if (op == Op::kUtf8) {
        if (!v.accepts(Binary) && v.type != Str) return false;
        if (!checking_ && (std::memchr(pool + v.n, 0, v.len) || !gfx::isValidUtf8(pool + v.n, v.len))) return false;
        v.type = Str;
    }
    if (!checking_) {
        if (dest.type != v.type || dest.n != v.n || dest.len != v.len) dirtyVars_ |= 1u << index;
        dest = v;
    }
    return true;
}

Program::Effect Program::dispatch(Id handler, Completion* reply) {
    if (!handler || !active()) return Effect::kNone;
    event_ = handler - 1;
    reply_ = reply;
    changed_ = false;
    dirtyVars_ = 0;
    step_ = 0;
    for (Id i = handler + 1; i < next(handler); i = next(i)) {
        ++step_;
        bool stop = false;
        if (!step(i, stop)) return fail(status_.ok() ? core::ErrorCode::kInvalidArgument : status_.code);
        if (stop) break;
    }
    reply_ = nullptr;
    if (!active()) return Effect::kExit;
    // A previously validated page cannot have acquired a binary line value
    // when neither its variables nor the page itself changed.
    if (!changed_ && !dirtyVars_) return Effect::kNone;
    uint16_t visible = 0;
    for (Id i = page_ + 1; i < next(page_); ++i) {
        if (!line(i, nullptr, 0, &visible)) return fail(core::ErrorCode::kInvalidArgument);
    }
    return changed_ || (dirtyVars_ & visible) ? Effect::kRedraw : Effect::kNone;
}

Program::Effect Program::handle(core::Action action) {
    if (!active()) return Effect::kNone;
    if (action == core::Action::kBack) { close(); return Effect::kExit; }
    const char* key = action == core::Action::kPrev ? INKSLIP_PSTR("prev") :
                      action == core::Action::kNext ? INKSLIP_PSTR("next") :
                      action == core::Action::kConfirm ? INKSLIP_PSTR("ok") : nullptr;
    return key ? dispatch(find(handlers_, key)) : Effect::kNone;
}

bool Program::line(Id token, char* out, size_t cap, uint16_t* visible) const {
    const char* s = text(token);
    size_t written = 0;
    auto append = [&](const char* p, size_t len) {
        if (!out || written + 1 >= cap) return;
        const size_t room = cap - written - 1;
        if (len > room) {
            len = room;
            while (len && (p[len] & 0xc0) == 0x80) --len;
            cap = written + len + 1;
        }
        for (size_t i = 0; i < len; ++i) {
            const uint8_t c = p[i];
            out[written++] = (c < 32 || c == 127) ? ' ' : p[i];
        }
    };
    while (*s) {
        if (*s != '{' && *s != '}') {
            const char* begin = s;
            while (*s && *s != '{' && *s != '}') ++s;
            append(begin, s - begin);
        } else if (*s == s[1]) {
            append(s, 1);
            s += 2;
        } else {
            if (*s++ != '{') return false;
            const char* end = std::strchr(s, '}');
            if (!end) return false;
            const int index = variable(s, end - s);
            if (index < 0 || vars_[index].type == Binary) return false;
            if (visible) *visible |= 1u << index;
            const auto& v = vars_[index];
            if (out) {
                if (v.type == Str) append(pool + v.n, v.len);
                else if (v.type == Bool) append(v.n ? "true" : "false", v.n ? 4 : 5);
                else {
                    char digits[12];
                    if (v.n < 0) std::snprintf(digits, sizeof(digits), "%d", static_cast<int>(v.n));
                    else std::snprintf(digits, sizeof(digits), "%u", static_cast<unsigned>(v.n));
                    append(digits, std::strlen(digits));
                }
            }
            s = end + 1;
        }
    }
    if (out && cap) out[written] = 0;
    return true;
}

void Program::formatLine(uint8_t index, char* out, size_t capacity) const {
    if (!out || !capacity) return;
    out[0] = 0;
    if (active() && index < lineCount()) line(page_ + 1 + index, out, capacity);
}

}  // namespace runtime::inkapp
