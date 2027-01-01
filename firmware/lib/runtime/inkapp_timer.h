#pragma once

#include "inkapp_host_generated.h"

namespace runtime::inkapp {

// One foreground run. Time advances only from the owning Screen's monotonic clock.
class TimerHost final : public IHost {
public:
    static constexpr uint32_t kGrant = capabilityBit(Capability::kTimer);
    static constexpr uint32_t kMaxDelayMs = 30u * 60000u;
    explicit TimerHost(uint32_t session) : id_(session) {}
    void authorize() { allowed_ = true; }
    void advance(uint32_t nowMs) { now_ = nowMs; }
    // A mismatch means the interpreter has a deferred rejection of its own.
    bool ready(uint8_t pending) const;
    Session info() const override;
    Code timerAfter(Ticket ticket, const TimerAfter& args) override;
    Reply poll() override;
    Code cancel(Ticket ticket) override;
    void close() override;

    Code fsStat(Ticket, const FsStat&) override { return Code::kUnsupported; }
    Code fsList(Ticket, const FsList&) override { return Code::kUnsupported; }
    Code fsRead(Ticket, const FsRead&) override { return Code::kUnsupported; }
    Code fsWrite(Ticket, const FsWrite&) override { return Code::kUnsupported; }
    Code fsMkdir(Ticket, const FsMkdir&) override { return Code::kUnsupported; }
    Code fsMove(Ticket, const FsMove&) override { return Code::kUnsupported; }
    Code fsRemove(Ticket, const FsRemove&) override { return Code::kUnsupported; }
    Code httpRequest(Ticket, const HttpRequest&) override { return Code::kUnsupported; }

private:
    struct Slot {
        uint32_t sequence = 0;
        uint32_t due = 0;
        Code code = Code::kOk;
    };
    static constexpr uint8_t kSlots = 2;
    Slot slots_[kSlots]{};
    uint32_t id_, now_ = 0, last_ = 0, window_ = 0;
    uint8_t submitted_ = 0;
    bool allowed_ = false;
};

}  // namespace runtime::inkapp
