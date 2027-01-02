#include "keymap.h"
#include "progmem.h"

namespace input {

namespace {

constexpr KeymapEntry kDualKeyEntries[] INKSLIP_PROGMEM = {
    {RawKeyId::kMid, RawPressKind::kShort, core::Action::kPrev},
    {RawKeyId::kMid, RawPressKind::kLong, core::Action::kBack},
    {RawKeyId::kMid, RawPressKind::kHold2s, core::Action::kHome},
    {RawKeyId::kRight, RawPressKind::kShort, core::Action::kNext},
    {RawKeyId::kRight, RawPressKind::kLong, core::Action::kConfirm},
    {RawKeyId::kRight, RawPressKind::kHold2s, core::Action::kQuickHold},
};

constexpr KeymapEntry kFourKeyEntries[] INKSLIP_PROGMEM = {
    {RawKeyId::kMid, RawPressKind::kShort, core::Action::kNext},
    {RawKeyId::kMid, RawPressKind::kLong, core::Action::kPageNext},
    {RawKeyId::kRight, RawPressKind::kShort, core::Action::kPrev},
    {RawKeyId::kRight, RawPressKind::kLong, core::Action::kPagePrev},
    {RawKeyId::kAux1, RawPressKind::kShort, core::Action::kConfirm},
    {RawKeyId::kAux1, RawPressKind::kHold2s, core::Action::kQuickHold},
    {RawKeyId::kAux2, RawPressKind::kShort, core::Action::kBack},
    {RawKeyId::kAux2, RawPressKind::kLong, core::Action::kHome},
};

}  // namespace

core::Action Keymap::translate(const RawKeyEvent& raw) const {
    if (!raw.valid() || !entries_) return core::Action::kNone;
    const RawPressKind kind =
        (raw.kind == RawPressKind::kRepeat) ? RawPressKind::kShort : raw.kind;
    for (size_t i = 0; i < count_; ++i) {
        KeymapEntry entry{};
        INKSLIP_PGM_MEMCPY(&entry, &entries_[i], sizeof(entry));
        if (entry.key == raw.key && entry.kind == kind) {
            return entry.action;
        }
    }
    return core::Action::kNone;
}

Keymap Keymap::dualKeyBoard() {
    return Keymap(kDualKeyEntries, sizeof(kDualKeyEntries) / sizeof(kDualKeyEntries[0]));
}

Keymap Keymap::fourKeyBoard() {
    return Keymap(kFourKeyEntries, sizeof(kFourKeyEntries) / sizeof(kFourKeyEntries[0]));
}

}  // namespace input
