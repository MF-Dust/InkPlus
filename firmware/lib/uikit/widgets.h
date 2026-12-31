#pragma once

#include <cstddef>
#include <cstdint>
#include "canvas.h"
#include "font_renderer.h"
#include "system_bar.h"
#include "types.h"

namespace uikit {

// Focus change result from ListView::moveFocus, carrying exact row-level damage rect (ADR-0008).
struct FocusDelta {
    core::Rect damage{};
    bool changed = false;
    bool scrolled = false;
};

enum class ListItemKind : uint8_t {
    kPlain = 0,   // Quiet key-value / file-size row
    kNavigation,  // Sub-screen or folder entry (16x16 right chevron)
    kToggle,      // Binary on/off switch (22x12 0px geometric switch)
    kSelector,    // Picker or inline cycle option (value + compact up/down chevrons)
    kStepper,     // Numeric stepper option (compact left/right arrows flanking value)
    kAction,      // Executable action (1px outlined 0px button)
    kBadge,       // Active/current status highlight (outlined badge)
};

struct ListItemView {
    const char* primary = nullptr;
    const char* secondary = nullptr;
    const uint8_t* icon16Pgm = nullptr;  // Optional 16x16 PROGMEM Lucide icon
    bool badge = false;                  // Shorthand for kBadge when kind == kPlain
    bool chevron = false;                // Shorthand for kNavigation when kind == kPlain
    bool preserveExtension = false;      // Keep file extension visible when ellipsizing primary
    ListItemKind kind = ListItemKind::kPlain;
    bool toggled = false;                // Switch state when kind == ListItemKind::kToggle

    static constexpr ListItemView plain(const char* primary, const char* secondary = nullptr,
                                        const uint8_t* icon = nullptr, bool keepExt = false) {
        return {primary, secondary, icon, false, false, keepExt, ListItemKind::kPlain, false};
    }
    static constexpr ListItemView navigation(const char* primary, const char* secondary = nullptr,
                                             const uint8_t* icon = nullptr) {
        return {primary, secondary, icon, false, true, false, ListItemKind::kNavigation, false};
    }
    static constexpr ListItemView toggle(const char* primary, bool on,
                                         const uint8_t* icon = nullptr,
                                         const char* secondary = nullptr) {
        return {primary, secondary, icon, false, false, false, ListItemKind::kToggle, on};
    }
    static constexpr ListItemView selector(const char* primary, const char* value,
                                           const uint8_t* icon = nullptr) {
        return {primary, value, icon, false, false, false, ListItemKind::kSelector, false};
    }
    static constexpr ListItemView stepper(const char* primary, const char* value,
                                          const uint8_t* icon = nullptr) {
        return {primary, value, icon, false, false, false, ListItemKind::kStepper, false};
    }
    static constexpr ListItemView action(const char* primary, const char* label,
                                         const uint8_t* icon = nullptr) {
        return {primary, label, icon, false, false, false, ListItemKind::kAction, false};
    }
    static constexpr ListItemView statusBadge(const char* primary, const char* tag,
                                              const uint8_t* icon = nullptr, bool keepExt = false) {
        return {primary, tag, icon, true, false, keepExt, ListItemKind::kBadge, false};
    }
};

// Scrollable viewport-agnostic list widget with focus-row local dirty rects and auto scrollbar.
class ListView {
public:
    static int16_t spaciousRowHeightFor(core::Rect viewport) {
        return viewport.h >= 200 ? 36 : 26;
    }

    static int16_t defaultRowHeightFor(core::Rect viewport) {
        return viewport.h >= 200 ? 24 : 21;
    }

    void configure(core::Rect area, uint16_t itemCount, int16_t rowHeight = 20);

    uint16_t count() const { return count_; }
    uint16_t selected() const { return selected_; }
    uint16_t scrollTop() const { return scrollTop_; }
    uint16_t visibleRows() const { return visibleRows_; }
    core::Rect area() const { return area_; }

    core::Rect rowRect(uint16_t itemIndex) const;
    FocusDelta setSelected(uint16_t index);
    FocusDelta moveFocus(int16_t delta, bool wrap = true);

    template <typename FetchFn>
    void render(gfx::Canvas& canvas, const gfx::FontRenderer& font, core::Rect damage,
                FetchFn&& fetchItem, bool showIcons = true) const {
        if (area_.empty() || !area_.intersects(damage)) return;
        const int16_t contentW = rowWidth();

        for (uint16_t row = 0; row < visibleRows_; ++row) {
            const uint16_t idx = static_cast<uint16_t>(scrollTop_ + row);
            if (idx >= count_) break;
            const core::Rect rr{area_.x, static_cast<int16_t>(area_.y + row * rowHeight_),
                                contentW, rowHeight_};
            if (!rr.intersects(damage)) continue;
            ListItemView item = fetchItem(idx);
            if (!showIcons) item.icon16Pgm = nullptr;
            const bool focused = (idx == selected_);
            const bool drawDivider = (idx + 1u < count_) && (row + 1u < visibleRows_);
            drawRow(canvas, font, rr, item, focused, drawDivider);
        }

        if (showScrollbar()) {
            const int16_t trackH = area_.h > 4 ? static_cast<int16_t>(area_.h - 4) : area_.h;
            // Track right edge sits flush on the shared right margin line (3px thumb: x .. x+3).
            drawScrollbar(canvas, {static_cast<int16_t>(area_.right() - marginX() - 3),
                                   static_cast<int16_t>(area_.y + 2), 3, trackH});
        }
    }

private:
    bool showScrollbar() const { return count_ > visibleRows_; }
    int16_t rowWidth() const;
    int16_t marginX() const;
    void drawRow(gfx::Canvas& canvas, const gfx::FontRenderer& font, core::Rect rr,
                 const ListItemView& item, bool focused, bool drawDivider) const;
    void drawScrollbar(gfx::Canvas& canvas, core::Rect track) const;

    core::Rect area_{};
    uint16_t count_ = 0;
    uint16_t selected_ = 0;
    uint16_t scrollTop_ = 0;
    uint16_t visibleRows_ = 1;
    int16_t rowHeight_ = 20;
};

struct TileItem {
    const char* label = nullptr;
    const uint8_t* icon24Pgm = nullptr;  // 24x24 PROGMEM Lucide icon
};

// Viewport-responsive icon grid (computes cols/rows dynamically from viewport Rect).
class TileGrid {
public:
    void configure(core::Rect area, uint16_t itemCount, int16_t minTileW = 54, int16_t minTileH = 44);

    uint16_t cols() const { return cols_; }
    uint16_t rows() const { return rows_; }
    uint16_t selected() const { return selected_; }
    core::Rect tileRect(uint16_t index) const;
    FocusDelta moveFocus(int16_t delta);

    void render(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                const TileItem* items, uint16_t count, core::Rect damage) const;

private:
    core::Rect area_{};
    uint16_t count_ = 0;
    uint16_t selected_ = 0;
    uint16_t cols_ = 1;
    uint16_t rows_ = 1;
    int16_t tileW_ = 54;
    int16_t tileH_ = 44;
    int16_t gap_ = 4;
};

// Shared adaptive UI pixel size helper: keeps 12px on 296x128 or when only 12px EmergencyFont is active,
// and scales cleanly up to largePx on 400x300 viewports with an external >=14px font.
uint8_t uiFontPxFor(core::Rect viewport, const gfx::FontRenderer& font, uint8_t largePx = 16u);

// Low-ghosting 0px crisp focus frame (white interior, 1px border, solid left accent bar).
void drawFocusBox(gfx::Canvas& canvas, core::Rect rect, int16_t accentW = 4);

// The same narrow strip is used for painting and for invalidating the selection.
core::Rect tileUnderline(core::Rect tile);

// Keep the icon and label stationary when the selection moves.
void drawModeTile(gfx::Canvas& canvas, const gfx::FontRenderer& font, core::Rect rect,
                  const uint8_t* iconPgm, uint8_t iconSize, const char* label, bool selected);

// Shared temperature unit strings (U+00B0 DEGREE SIGN + ASCII letter), 12px advance in mono font.
inline constexpr char kUnitCelsius[] = "\xC2\xB0" "C";

// Crisp 12px temperature unit ("°C"); later unit variants (e.g. °F) share the same path.
uint16_t drawDegreeC(gfx::Canvas& canvas, const gfx::FontRenderer& font, int16_t x, int16_t y,
                     bool black = true);

// 0px square-corner crisp 1-bit progress bar.
void drawProgressBar(gfx::Canvas& canvas, core::Rect rect, uint32_t current, uint32_t total,
                     bool black = true);

// Crisp QR card with auto-scaled integer modules and optional caption inside any Rect.
void drawQrCard(gfx::Canvas& canvas, const gfx::FontRenderer& font, core::Rect area,
                const char* payload, const char* caption = nullptr,
                bool invertForDarkMode = false);

// Shared vertical dotted-track + 3px crisp thumb scrollbar used by ListView and modal lists.
void drawScrollbar(gfx::Canvas& canvas, core::Rect track, uint16_t total, uint16_t visible,
                   uint16_t scrollTop, int16_t minThumbH = 10);

// Shared top header bar (SystemBar height, marginX-aligned title, optional right text or battery,
// and inset 1px divider). Used by Reader subviews and Standby screens.
void drawHeaderBar(gfx::Canvas& canvas, const gfx::FontRenderer& font, core::Rect viewport,
                   const char* title, const char* rightText = nullptr,
                   const compositor::BatteryIndicator* battery = nullptr);

// Centered empty/status state block (optional 24x24 Lucide icon + title + optional subtitle)
// clamped to SystemBar::marginXFor(area).
void drawEmptyState(gfx::Canvas& canvas, const gfx::FontRenderer& font, core::Rect area,
                    const uint8_t* icon24Pgm, const char* title, const char* subtitle = nullptr);

// Wrapped multi-line UTF-8 text block inside any Rect. Returns number of drawn lines.
uint16_t drawTextBlock(gfx::Canvas& canvas, const gfx::FontRenderer& font, core::Rect area,
                       const char* utf8, bool black = true, uint16_t maxLines = 16u);

}  // namespace uikit
