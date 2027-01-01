#include "inkapp_internal.h"
#include "utf8.h"

namespace runtime::inkapp {

Document::Id Program::completion(const char* label, bool success) const {
    for (Id i = handlers_ + 1; i < next(handlers_); i = next(i + 1)) {
        const char* name = text(i);
        if (!INKSLIP_PGM_STRNCMP(name, success ? INKSLIP_PSTR("done:") : INKSLIP_PSTR("fail:"), 5) &&
            !std::strcmp(name + 5, label)) return i + 1;
    }
    return 0;
}

bool Program::checkLabels() const {
    // A timer may re-arm itself once in its own success handler. It still
    // needs one independent initial submission and a fresh ticket per turn.
    for (Id i = handlers_ + 1; i < next(handlers_); i = next(i + 1)) {
        if (!std::strchr(text(i), ':')) continue;
        unsigned matches = 0, renewals = 0;
        bool timer = false;
        for (Id j = handlers_ + 1; j < next(handlers_); j = next(j + 1)) {
            for (Id k = j + 2; k < next(j + 1); k = next(k)) {
                if (!find(k, INKSLIP_PSTR("args")) ||
                    std::strcmp(text(find(k, INKSLIP_PSTR("as"))), text(i) + 5)) continue;
                const bool after = lookup(kOpNames, text(find(k, INKSLIP_PSTR("op")))) ==
                                   static_cast<int>(Op::kTimerAfter);
                if (after && !INKSLIP_PGM_STRNCMP(text(j), INKSLIP_PSTR("done:"), 5) &&
                    !std::strcmp(text(j) + 5, text(i) + 5)) {
                    ++renewals;
                } else {
                    ++matches;
                    timer = after;
                }
            }
        }
        if (matches != 1 || renewals > 1 || (renewals && !timer)) return false;
    }
    return true;
}

bool Program::request(Op op, Id label, Id args) {
    if (kind(args) != Object) return false;
    Code code = Code::kOk;
    if (checking_) {
        return completion(text(label), true) && completion(text(label), false) && submit(op, args, {}, code);
    }
    unsigned inFlight = 0;
    for (unsigned i = 0; i < pendingCount_; ++i) {
        if (!std::strcmp(text(label), text(pending_[i].label))) return true;
        if (pending_[i].code == Code::kOk) ++inFlight;
    }
    if (pendingCount_ == kPending + 1 || sequence_ == UINT32_MAX) {
        status_ = core::Status::Fail(core::ErrorCode::kResourceExhausted);
        return false;
    }
    // Reserve space before the call. Rejections never re-enter the current event.
    const Ticket ticket{session_.id, ++sequence_};
    if (host_ && inFlight >= session_.limits.pending) code = Code::kBusy;
    else if (!submit(op, args, ticket, code)) return false;
    pending_[pendingCount_++] = {ticket.sequence, label, code};
    return true;
}

bool Program::copyReply(const Reply& r, Completion& result) {
    // Compact only live variable data, preserving aliases. Literal strings are
    // below used and never move. Host views must not survive the next call.
    Id dst = used, cursor = used;
    const unsigned n = count(variables_);
    for (;;) {
        Id first = sizeof(pool);
        for (unsigned i = 0; i < n; ++i) {
            const auto& v = vars_[i];
            // Strings and binary values only store pool offsets, never 64-bit numbers.
            const Id pos = static_cast<Id>(v.n);
            if ((v.type == Str || v.type == Binary) && pos >= cursor && pos < first) first = pos;
        }
        if (first == sizeof(pool)) break;
        Id length = 0;
        for (unsigned i = 0; i < n; ++i) {
            auto& v = vars_[i];
            if ((v.type == Str || v.type == Binary) && static_cast<Id>(v.n) == first) {
                v.n = dst;
                length = v.len + 1;
            }
        }
        std::memmove(pool + dst, pool + first, length);
        cursor = first + length;
        dst += length;
    }
    const char* code = kCodeNames;
    for (unsigned i = 0; i < static_cast<unsigned>(r.code); ++i) {
        if (!INKSLIP_PGM_READ_U8(code)) return false;
        code = afterWord(code);
    }
    if (!INKSLIP_PGM_READ_U8(code)) return false;
    const Id length = afterWord(code) - code;
    if (dst + length + 2u > sizeof(pool)) return false;
    INKSLIP_PGM_MEMCPY(pool + dst, code, length);
    result.code = {dst, static_cast<Id>(length - 1), Str};
    dst += length;
    const bool ok = r.code == Code::kOk;
    const uint32_t data = ok ? r.data.size : 0, name = ok ? r.name.size : 0;
    const auto max = session_.limits.responseBytes;
    if (data > max || name > max - data || dst + data + name + 2 > sizeof(pool) ||
        (data && !r.data.data) || (name && (!r.name.data || std::memchr(r.name.data, 0, name) ||
         !gfx::isValidUtf8(r.name.data, name)))) return false;
    if (data) std::memcpy(pool + dst, r.data.data, data);
    result.data = {dst, static_cast<Id>(data), Binary};
    dst += data;
    pool[dst++] = 0;
    if (name) std::memcpy(pool + dst, r.name.data, name);
    result.name = {dst, static_cast<Id>(name), Str};
    pool[dst + name] = 0;
#if defined(INKSLIP_INKAPP_JSON)
    result.end = dst + name + 1;
#endif
    if (ok) {
        result.status = r.status;
        result.size = r.size;
        result.next = r.next;
        result.directory = r.directory;
    }
    return true;
}

Program::Effect Program::tick() {
    if (!active() || !pendingCount_) return Effect::kNone;
    Reply reply{};
    unsigned i = 0;
    while (i < pendingCount_ && pending_[i].code == Code::kOk) ++i;
    if (i < pendingCount_) {
        reply.code = pending_[i].code;
    } else {
        reply = host_->poll();
        if (reply.ticket.session != session_.id || !reply.ticket.sequence) return Effect::kNone;
        for (i = 0; i < pendingCount_; ++i) if (pending_[i].sequence == reply.ticket.sequence) break;
        if (i == pendingCount_) return Effect::kNone;
    }
    const Id label = pending_[i].label;
    --pendingCount_;
    for (; i < pendingCount_; ++i) pending_[i] = pending_[i + 1];
    const bool ok = reply.code == Code::kOk;
    event_ = completion(text(label), ok) - 1;
    step_ = 0;
    Completion copy{};
    if (!copyReply(reply, copy)) return fail(core::ErrorCode::kResourceExhausted);
    if (ok) failures_ = 0;
    else if (++failures_ > 8) return fail(core::ErrorCode::kResourceExhausted);
    const auto effect = dispatch(event_ + 1, &copy);
    if (!pendingCount_) failures_ = 0;
    return effect;
}

}  // namespace runtime::inkapp
