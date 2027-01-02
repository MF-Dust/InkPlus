#pragma once

#include <cstdint>

#include "events.h"

namespace input {

// Zero-heap bounded action FIFO with repeat pacing, tail coalescing, expiry, and screen-gen drop.
// Overflow policy: drops the oldest queued slot so freshest input survives and increments droppedOut.
class ActionBacklog {
public:
    static constexpr uint8_t kCapacity = 8u;
    static constexpr uint32_t kMaxEventAgeMs = 4000u;
    static constexpr uint32_t kRepeatPaceMs = 100u;

    // Enqueues an action. Returns true if accepted without overflow (including coalesced repeats).
    // Returns false for Action::kNone or when overflow caused the oldest entry to be dropped.
    bool push(core::Action act, uint32_t nowMs, bool isRepeat, uint32_t screenGen,
              uint32_t& droppedOut) {
        if (act == core::Action::kNone) return false;

        if (count_ > 0u && gen_ != screenGen) {
            droppedOut += count_;
            clear();
        }
        gen_ = screenGen;

        const uint16_t now10 = static_cast<uint16_t>(nowMs / 10u);
        if (isRepeat && count_ > 0u) {
            const uint8_t tail = static_cast<uint8_t>((head_ + count_ - 1u) % kCapacity);
            const bool tailIsRepeat = (repeatBits_ & static_cast<uint8_t>(1u << tail)) != 0u;
            if (tailIsRepeat && actions_[tail] == static_cast<uint8_t>(act)) {
                ts10ms_[tail] = now10;
                return true;
            }
        }

        bool overflowed = false;
        if (count_ == kCapacity) {
            repeatBits_ &= static_cast<uint8_t>(~(1u << head_));
            head_ = static_cast<uint8_t>((head_ + 1u) % kCapacity);
            --count_;
            ++droppedOut;
            overflowed = true;
        }

        const uint8_t slot = static_cast<uint8_t>((head_ + count_) % kCapacity);
        actions_[slot] = static_cast<uint8_t>(act);
        ts10ms_[slot] = now10;
        const uint8_t bit = static_cast<uint8_t>(1u << slot);
        if (isRepeat) {
            repeatBits_ |= bit;
        } else {
            repeatBits_ &= static_cast<uint8_t>(~bit);
        }
        ++count_;
        return !overflowed;
    }

    // Removes all queued repeat entries in-place while preserving discrete FIFO order.
    void cancelRepeats() {
        if (count_ == 0u || repeatBits_ == 0u) return;
        uint8_t newCount = 0u;
        for (uint8_t i = 0u; i < count_; ++i) {
            const uint8_t src = static_cast<uint8_t>((head_ + i) % kCapacity);
            if ((repeatBits_ & static_cast<uint8_t>(1u << src)) != 0u) continue;
            const uint8_t dst = static_cast<uint8_t>((head_ + newCount) % kCapacity);
            if (dst != src) {
                actions_[dst] = actions_[src];
                ts10ms_[dst] = ts10ms_[src];
            }
            ++newCount;
        }
        count_ = newCount;
        repeatBits_ = 0u;
        if (count_ == 0u) head_ = 0u;
    }

    // Pops the next ready action. Discrete entries bypass repeat pacing; repeats obey kRepeatPaceMs.
    core::Action popReady(uint32_t nowMs, uint32_t currentScreenGen, uint32_t& droppedOut) {
        if (count_ == 0u) return core::Action::kNone;
        if (gen_ != currentScreenGen) {
            droppedOut += count_;
            clear();
            return core::Action::kNone;
        }

        const uint16_t now10 = static_cast<uint16_t>(nowMs / 10u);
        while (count_ > 0u) {
            const uint16_t age10 = static_cast<uint16_t>(now10 - ts10ms_[head_]);
            if (age10 > static_cast<uint16_t>(kMaxEventAgeMs / 10u)) {
                repeatBits_ &= static_cast<uint8_t>(~(1u << head_));
                head_ = static_cast<uint8_t>((head_ + 1u) % kCapacity);
                --count_;
                ++droppedOut;
                continue;
            }

            const uint8_t bit = static_cast<uint8_t>(1u << head_);
            const bool isRep = (repeatBits_ & bit) != 0u;
            if (isRep && hasRepeatTime_ && (nowMs - lastRepeatMs_) < kRepeatPaceMs) {
                return core::Action::kNone;
            }

            const core::Action act = static_cast<core::Action>(actions_[head_]);
            repeatBits_ &= static_cast<uint8_t>(~bit);
            head_ = static_cast<uint8_t>((head_ + 1u) % kCapacity);
            --count_;
            if (isRep) {
                lastRepeatMs_ = nowMs;
                hasRepeatTime_ = true;
            }
            return act;
        }
        return core::Action::kNone;
    }

    uint8_t size() const { return count_; }

    void clear() {
        head_ = 0u;
        count_ = 0u;
        repeatBits_ = 0u;
    }

private:
    uint32_t gen_ = 0u;
    uint32_t lastRepeatMs_ = 0u;
    uint16_t ts10ms_[kCapacity]{};
    uint8_t actions_[kCapacity]{};
    uint8_t repeatBits_ = 0u;
    uint8_t head_ = 0u;
    uint8_t count_ = 0u;
    bool hasRepeatTime_ = false;
};

}  // namespace input
