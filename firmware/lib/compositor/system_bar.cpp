#include "system_bar.h"
#include "progmem.h"

#include <cstdio>
#include <cstring>

namespace compositor {

static int16_t batteryFillWidth(uint16_t percent) {
    if (percent >= 100u) return 12;
    const auto width = static_cast<int16_t>((percent * 12u + 50u) / 100u);
    return percent && !width ? 1 : width;
}

bool BatteryIndicator::operator==(const BatteryIndicator& other) const {
    if (style != other.style || valid != other.valid) return false;
    return value == other.value || (style == services::BatteryDisplay::kIcon &&
                                    batteryFillWidth(value) == batteryFillWidth(other.value));
}

static void drawBatteryIcon(gfx::Canvas& canvas, int16_t x, int16_t y, uint8_t percent, bool black) {
    canvas.drawRect(x, y, 16, 9, black);
    canvas.fillRect(static_cast<int16_t>(x + 16), static_cast<int16_t>(y + 3), 2, 3, black);
    const int16_t fillW = batteryFillWidth(percent);
    if (fillW > 0) {
        canvas.fillRect(static_cast<int16_t>(x + 2), static_cast<int16_t>(y + 2), fillW, 5, black);
    }
}

BatteryIndicator BatteryIndicator::from(bool valid, uint8_t percent, float volts, uint8_t display) {
    if (!valid) return {};
    const auto style = static_cast<services::BatteryDisplay>(display);
    if (style == services::BatteryDisplay::kVoltage) {
        if (!(volts > 0.0f && volts < 10.0f)) return {};
        return {static_cast<uint16_t>(volts * 100.0f + 0.5f), style, true};
    }
    return {static_cast<uint16_t>(percent > 100u ? 100u : percent), style, true};
}

static void drawSdIcon12(gfx::Canvas& canvas, int16_t x, int16_t y) {
    // Crisp 12x12 chamfered SD card outline with 3 contact pins.
    canvas.drawHLine(x, y, 9, true);
    canvas.setPixel(static_cast<int16_t>(x + 9), static_cast<int16_t>(y + 1), true);
    canvas.setPixel(static_cast<int16_t>(x + 10), static_cast<int16_t>(y + 2), true);
    canvas.drawVLine(static_cast<int16_t>(x + 11), static_cast<int16_t>(y + 3), 9, true);
    canvas.drawHLine(x, static_cast<int16_t>(y + 11), 12, true);
    canvas.drawVLine(x, y, 12, true);
    canvas.drawVLine(static_cast<int16_t>(x + 3), static_cast<int16_t>(y + 3), 3, true);
    canvas.drawVLine(static_cast<int16_t>(x + 5), static_cast<int16_t>(y + 3), 3, true);
    canvas.drawVLine(static_cast<int16_t>(x + 7), static_cast<int16_t>(y + 3), 3, true);
}

static void drawNetworkIcon12(gfx::Canvas& canvas, int16_t x, int16_t y, NetworkStatus net) {
    if (net == NetworkStatus::kAp) {
        // Solid 12x12 AP hotspot badge with inverted antenna + side arcs.
        canvas.fillRect(x, y, 12, 12, true);
        canvas.fillRect(static_cast<int16_t>(x + 5), static_cast<int16_t>(y + 2), 2, 2, false);
        canvas.drawVLine(static_cast<int16_t>(x + 5), static_cast<int16_t>(y + 5), 5, false);
        canvas.drawVLine(static_cast<int16_t>(x + 6), static_cast<int16_t>(y + 5), 5, false);
        canvas.drawVLine(static_cast<int16_t>(x + 2), static_cast<int16_t>(y + 3), 4, false);
        canvas.drawVLine(static_cast<int16_t>(x + 9), static_cast<int16_t>(y + 3), 4, false);
        return;
    }
    if (net == NetworkStatus::kSta) {
        // Solid 3-band Wi-Fi signal icon spanning [x, x+12).
        canvas.drawHLine(static_cast<int16_t>(x + 1), static_cast<int16_t>(y + 2), 10, true);
        canvas.setPixel(x, static_cast<int16_t>(y + 3), true);
        canvas.setPixel(static_cast<int16_t>(x + 11), static_cast<int16_t>(y + 3), true);
        canvas.drawHLine(static_cast<int16_t>(x + 3), static_cast<int16_t>(y + 5), 6, true);
        canvas.setPixel(static_cast<int16_t>(x + 2), static_cast<int16_t>(y + 6), true);
        canvas.setPixel(static_cast<int16_t>(x + 9), static_cast<int16_t>(y + 6), true);
        canvas.drawHLine(static_cast<int16_t>(x + 4), static_cast<int16_t>(y + 8), 4, true);
        canvas.fillRect(static_cast<int16_t>(x + 5), static_cast<int16_t>(y + 10), 2, 2, true);
        return;
    }
    if (net == NetworkStatus::kConnecting) {
        // Dashed Wi-Fi arcs spanning [x, x+12) to stay distinct from solid kSta.
        for (int16_t dx = 1; dx <= 10; dx += 2) {
            canvas.setPixel(static_cast<int16_t>(x + dx), static_cast<int16_t>(y + 2), true);
        }
        canvas.setPixel(x, static_cast<int16_t>(y + 3), true);
        canvas.setPixel(static_cast<int16_t>(x + 11), static_cast<int16_t>(y + 3), true);
        for (int16_t dx = 3; dx <= 8; dx += 2) {
            canvas.setPixel(static_cast<int16_t>(x + dx), static_cast<int16_t>(y + 5), true);
        }
        canvas.setPixel(static_cast<int16_t>(x + 2), static_cast<int16_t>(y + 6), true);
        canvas.setPixel(static_cast<int16_t>(x + 9), static_cast<int16_t>(y + 6), true);
        canvas.setPixel(static_cast<int16_t>(x + 5), static_cast<int16_t>(y + 10), true);
    }
}

int16_t BatteryIndicator::draw(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                               int16_t left, int16_t right, int16_t textY) const {
    if (!valid) return right;
    using services::BatteryDisplay;
    const bool icon = style == BatteryDisplay::kIcon || style == BatteryDisplay::kIconPercent;
    char label[8]{};
    if (style == BatteryDisplay::kVoltage) {
        INKSLIP_SNPRINTF_P(label, sizeof(label), INKSLIP_PSTR("%u.%02uV"), value / 100u, value % 100u);
    } else if (style != BatteryDisplay::kIcon) {
        INKSLIP_SNPRINTF_P(label, sizeof(label), INKSLIP_PSTR("%u%%"), static_cast<unsigned>(value));
    }
    const int16_t x = static_cast<int16_t>(right - (icon ? 18 : 0) -
                                            (icon && label[0] ? 3 : 0) - font.measureText(label));
    if (x < left) return right;
    const int16_t iconY = static_cast<int16_t>(textY + (static_cast<int16_t>(font.pixelSize()) - 8) / 2);
    if (icon) drawBatteryIcon(canvas, right - 18, iconY, static_cast<uint8_t>(value), true);
    if (label[0]) font.drawText(canvas, x, textY, label, true);
    return static_cast<int16_t>(x - 6);
}

core::Rect SystemBar::setState(const SystemBarState& next, core::Rect viewport) {
    core::Rect damage = bounds(viewport);
    if (std::strcmp(state_.title, next.title) == 0 &&
        std::strcmp(state_.clockText, next.clockText) == 0 &&
        state_.sdMounted == next.sdMounted &&
        state_.network == next.network) {
        if (state_.battery == next.battery) return {};
        if (state_.battery.valid && next.battery.valid &&
            state_.battery.style == services::BatteryDisplay::kIcon &&
            next.battery.style == services::BatteryDisplay::kIcon) {
            const int16_t right = static_cast<int16_t>(damage.right() - marginXFor(viewport));
            damage = {static_cast<int16_t>(right - 18), static_cast<int16_t>(damage.y + (damage.h - 10) / 2), 18, 9};
        }
    }
    state_ = next;
    return damage;
}

void SystemBar::render(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                       core::Rect viewport, core::Rect damage) {
    if (disabled_) return;
    const core::Rect bar = bounds(viewport);
    if (!bar.intersects(damage)) return;
    canvas.fillRect(bar, false);

    const int16_t marginX = marginXFor(viewport);
    const int16_t left = static_cast<int16_t>(bar.x + marginX);
    const int16_t contentH = static_cast<int16_t>(bar.h - 2);
    const uint8_t prevPx = font.pixelSize();
    const uint8_t px = (viewport.h >= 200 && viewport.w >= 340 && font.nativePixelSize() >= 14u) ? 14u : 12u;
    font.setTargetPixelSize(px);
    const int16_t textY = static_cast<int16_t>(bar.y + (contentH - px) / 2);

    int16_t rightEdge = static_cast<int16_t>(bar.right() - marginX);

    // Right-to-left compact status cluster: [Net 12x12] [SD 12x12] [HH:MM] [85% icon]
    rightEdge = state_.battery.draw(canvas, font, left + 24, rightEdge, textY);

    if (state_.clockText[0]) {
        const uint16_t cw = font.measureText(state_.clockText);
        const int16_t cx = static_cast<int16_t>(rightEdge - static_cast<int16_t>(cw));
        if (cx > left + 24) {
            font.drawText(canvas, cx, textY, state_.clockText, true);
            rightEdge = static_cast<int16_t>(cx - 6);
        }
    }

    const int16_t iconY = static_cast<int16_t>(bar.y + (contentH - 12) / 2);
    if (state_.sdMounted) {
        const int16_t bx = static_cast<int16_t>(rightEdge - 12);
        if (bx > left + 24) {
            drawSdIcon12(canvas, bx, iconY);
            rightEdge = static_cast<int16_t>(bx - 4);
        }
    }
    if (state_.network != NetworkStatus::kOff) {
        const int16_t bx = static_cast<int16_t>(rightEdge - 12);
        if (bx > left + 24) {
            drawNetworkIcon12(canvas, bx, iconY, state_.network);
            rightEdge = static_cast<int16_t>(bx - 4);
        }
    }

    if (state_.title[0]) {
        const int16_t maxTitleW = static_cast<int16_t>(rightEdge - left);
        if (maxTitleW > 12) {
            font.drawTextEllipsis(canvas, left, textY, static_cast<uint16_t>(maxTitleW),
                                  state_.title, true);
        }
    }

    // Inset 1px divider line with 1px white gap below it so focused content never fuses into the rule.
    const int16_t divY = static_cast<int16_t>(bar.bottom() - 2);
    if (bar.w > marginX * 2) {
        canvas.drawHLine(left, divY, static_cast<int16_t>(bar.w - marginX * 2), true);
    } else {
        canvas.drawHLine(bar.x, divY, bar.w, true);
    }
    font.setTargetPixelSize(prevPx);
}

}  // namespace compositor
