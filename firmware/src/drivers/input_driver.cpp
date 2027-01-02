#include "input_driver.h"

#include "boards/board_select.h"

#if INKSLIP_TARGET_EMBEDDED
#include <Arduino.h>

namespace drivers {

namespace {
inline bool readActive(int8_t pin) {
    if (pin < 0) return false;
    const int v = digitalRead(pin);
    return board::kKeyActiveLow ? (v == LOW) : (v == HIGH);
}
}  // namespace

InputDriver::InputDriver(BusManager& bus) : bus_(bus), keymap_(input::Keymap::dualKeyBoard()) {}

void InputDriver::setRightKeyMode(uint8_t rightKeyPinMode) {
    if constexpr (board::kHasDualRightKeyAutoDetect) {
        const uint8_t nextKey = static_cast<uint8_t>(rightKeyPinMode + 1u);
        if (configuredRightModePlusOne_ == nextKey) return;
        configuredRightModePlusOne_ = nextKey;
        sm_.reset();
        pendingAction_ = core::Action::kNone;
        pendingRepeat_ = false;
        lastWasRepeat_ = false;
        lockedRightPin_ = (rightKeyPinMode == 1u)
                              ? board::kPinKeyRightGpio3
                              : (rightKeyPinMode == 2u ? board::kPinKeyRightGpio5 : 0u);
        bus_.setRightKeyPin(lockedRightPin_);
    } else {
        (void)rightKeyPinMode;
    }
}

core::Action InputDriver::poll(uint32_t nowMs, bool& anyKeyDownOut) {
    bool isRepeat = false;
    return poll(nowMs, anyKeyDownOut, isRepeat);
}

core::Action InputDriver::poll(uint32_t nowMs, bool& anyKeyDownOut, bool& isRepeatOut) {
    anyKeyDownOut = false;
    isRepeatOut = false;
    lastWasRepeat_ = false;

    core::Action firstAct = pendingAction_;
    bool firstRep = pendingRepeat_;
    pendingAction_ = core::Action::kNone;
    pendingRepeat_ = false;

    auto record = [&](const input::RawKeyEvent& ev) {
        if (!ev.valid()) return;
        const core::Action act = keymap_.translate(ev);
        if (act == core::Action::kNone) return;
        const bool rep = (ev.kind == input::RawPressKind::kRepeat);
        if (firstAct == core::Action::kNone) {
            firstAct = act;
            firstRep = rep;
        } else if (pendingAction_ == core::Action::kNone) {
            pendingAction_ = act;
            pendingRepeat_ = rep;
        }
    };

    if constexpr (board::kHasMidKey && board::kPinKeyMid >= 0) {
        if (bus_.isMiddleKeySafeToRead()) {
            const bool pressed = readActive(board::kPinKeyMid);
            if (pressed) anyKeyDownOut = true;
            record(sm_.update(input::RawKeyId::kMid, pressed, nowMs));
        }
    }

    if constexpr (board::kHasDualRightKeyAutoDetect) {
        if (bus_.isRightKeySafeToRead()) {
            const bool g3 = (lockedRightPin_ == 0u || lockedRightPin_ == board::kPinKeyRightGpio3)
                                ? (digitalRead(board::kPinKeyRightGpio3) == LOW)
                                : false;
            const bool g5 = (lockedRightPin_ == 0u || lockedRightPin_ == board::kPinKeyRightGpio5)
                                ? (digitalRead(board::kPinKeyRightGpio5) == LOW)
                                : false;
            if (g3 || g5) anyKeyDownOut = true;
            // Debounce each candidate independently so alternating glitches
            // cannot add up to a press. Both low is ambiguous in auto mode.
            using Key = input::RawKeyId;
            auto ev = sm_.update(Key::kRight, g3 && !g5, nowMs);
            const auto gpio5 = sm_.update(Key::kAux1, g5 && !g3, nowMs);
            if (lockedRightPin_ == 0u && g3 != g5 &&
                sm_.isKeyDown(g3 ? Key::kRight : Key::kAux1)) {
                lockedRightPin_ = g3 ? board::kPinKeyRightGpio3 : board::kPinKeyRightGpio5;
                bus_.setRightKeyPin(lockedRightPin_);
            }
            if (lockedRightPin_ == board::kPinKeyRightGpio5) {
                ev = gpio5;
                ev.key = Key::kRight;
            }
            record(ev);
        }
    } else if constexpr (board::kHasRightKey && board::kPinKeyRight >= 0) {
        if (bus_.isRightKeySafeToRead()) {
            const bool pressed = readActive(board::kPinKeyRight);
            if (pressed) anyKeyDownOut = true;
            record(sm_.update(input::RawKeyId::kRight, pressed, nowMs));
        }
    }

    isRepeatOut = firstRep;
    lastWasRepeat_ = firstRep;
    return firstAct;
}

}  // namespace drivers
#endif
