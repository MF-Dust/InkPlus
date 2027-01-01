#include "inkapp_timer.h"
#include "inkapp_program.h"

namespace runtime::inkapp {

Session TimerHost::info() const {
    return {id_, allowed_ ? kGrant : 0u,
            {Program::kMaxBytes, sizeof(Program), 16, 4, 32, kSlots, 0, 0, 0, 0, kMaxDelayMs}};
}

Code TimerHost::timerAfter(Ticket t, const TimerAfter& args) {
    if (!id_ || t.session != id_ || t.sequence <= last_) return Code::kStale;
    if (!allowed_) return Code::kDenied;
    if (!args.delayMs) return Code::kInvalid;
    if (args.delayMs > kMaxDelayMs) return Code::kQuota;
    if (!submitted_ || now_ - window_ >= 1000u) {
        window_ = now_;
        submitted_ = 0;
    }
    if (submitted_ >= 8) return Code::kQuota;
    for (auto& slot : slots_) {
        if (slot.sequence) continue;
        last_ = t.sequence;
        slot = {t.sequence, now_ + args.delayMs, Code::kOk};
        ++submitted_;
        return Code::kOk;
    }
    return Code::kBusy;
}

bool TimerHost::ready(uint8_t pending) const {
    unsigned occupied = 0;
    for (const auto& slot : slots_) {
        if (!slot.sequence) continue;
        if (static_cast<int32_t>(now_ - slot.due) >= 0) return true;
        ++occupied;
    }
    return occupied != pending;
}

Reply TimerHost::poll() {
    Slot* first = nullptr;
    for (auto& slot : slots_) {
        if (!slot.sequence || static_cast<int32_t>(now_ - slot.due) < 0) continue;
        if (!first || static_cast<int32_t>(slot.due - first->due) < 0 ||
            (slot.due == first->due && slot.sequence < first->sequence)) first = &slot;
    }
    if (!first) return {};
    Reply result{{id_, first->sequence}, first->code};
    *first = {};
    return result;
}

Code TimerHost::cancel(Ticket t) {
    if (!id_ || t.session != id_ || !t.sequence) return Code::kStale;
    for (auto& slot : slots_) {
        if (slot.sequence != t.sequence) continue;
        if (static_cast<int32_t>(now_ - slot.due) < 0) {
            slot.due = now_;
            slot.code = Code::kCancelled;
        }
        return Code::kOk;
    }
    return Code::kStale;
}

void TimerHost::close() {
    id_ = 0;
    allowed_ = false;
    for (auto& slot : slots_) slot = {};
}

}  // namespace runtime::inkapp
