#pragma once

#include "drivers/bus_manager.h"
#include "events.h"
#include "key_state_machine.h"
#include "keymap.h"

namespace drivers {

// Hardware input driver sampling physical keys safely via BusManager, auto-detecting V2.3x/V2.41+
// right-key pin, and translating RawKeyEvents to semantic core::Action via Keymap (ADR-0010).
class InputDriver {
public:
    explicit InputDriver(BusManager& bus);

    void setRightKeyMode(uint8_t rightKeyPinMode);
    void setRepeatMask(uint8_t mask) { sm_.setRepeatMask(mask); }
    uint8_t lockedRightPin() const { return lockedRightPin_; }
    uint8_t keyDownMask() const { return sm_.keyDownMask(); }
    bool lastEventWasRepeat() const { return lastWasRepeat_; }

    core::Action poll(uint32_t nowMs, bool& anyKeyDownOut);
    core::Action poll(uint32_t nowMs, bool& anyKeyDownOut, bool& isRepeatOut);

private:
    BusManager& bus_;
    input::KeyStateMachine sm_{};
    input::Keymap keymap_{};
    uint8_t lockedRightPin_ = 0u;  // 0=auto, 3=GPIO3, 5=GPIO5
    uint8_t configuredRightModePlusOne_ = 0u;  // 0=never configured, 1=auto(0), 2=GPIO3(1), 3=GPIO5(2)
    core::Action pendingAction_ = core::Action::kNone;
    bool pendingRepeat_ = false;
    bool lastWasRepeat_ = false;
};

}  // namespace drivers
