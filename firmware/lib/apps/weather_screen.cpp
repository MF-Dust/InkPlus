#include "utility_screens.h"
#include "utility_screens_internal.h"

#include <cstdio>
#include <cstring>

#include "display_numerals.h"
#include "display_time.h"
#include "progmem.h"
#include "system_bar.h"

namespace apps {

namespace {
using detail::activeLang;
using detail::weatherIconByCode;
using services::i18n::Lang;
using services::i18n::StrId;
using services::i18n::tr;
using services::WeatherSnapshot;

template <typename... Args>
void formatI18n(char* out, size_t cap, const char* fmt, Args... args) {
    if (cap == 0u) return;
    std::snprintf(out, cap, fmt, args...);
}

void formatWeatherTitle(char* out, size_t cap, const char* title, const char* city) {
    if (!out || cap == 0u) return;
    if (city && city[0] != '\0') {
        std::snprintf(out, cap, "%s - %s", title, city);
        // Avoid splitting a multi-byte UTF-8 sequence at the truncation boundary.
        size_t len = std::strlen(out);
        if (len > 0u && (static_cast<uint8_t>(out[len - 1u]) & 0xC0u) == 0x80u) {
            size_t start = len - 1u;
            while (start > 0u && (static_cast<uint8_t>(out[start]) & 0xC0u) == 0x80u) --start;
            const uint8_t lead = static_cast<uint8_t>(out[start]);
            size_t expected = 1u;
            if ((lead & 0xE0u) == 0xC0u) expected = 2u;
            else if ((lead & 0xF0u) == 0xE0u) expected = 3u;
            else if ((lead & 0xF8u) == 0xF0u) expected = 4u;
            if (start + expected > len) out[start] = '\0';
        } else if (len > 0u && static_cast<uint8_t>(out[len - 1u]) >= 0xC0u) {
            out[len - 1u] = '\0';
        }
    } else {
        std::snprintf(out, cap, "%s", title);
    }
}

// Scheme B (Swiss Grid): rendering and damage tracking share identical rectangles.
struct WeatherLayout {
    core::Rect current;   // Left column: hero weather icon, temperature, metrics
    core::Rect status;    // Bottom band of left column: updated time / sync badge
    core::Rect forecast;  // Right upper: 3-day rows with iconized POP & range bars
    core::Rect indoor;    // Right lower: indoor sensor strip (empty if no sensor)
    int16_t dividerX;     // Vertical divider x (-1 if omitted)
    bool large;
};

WeatherLayout weatherLayout(core::Rect vp, const runtime::AppState& st) {
    const int16_t top = compositor::SystemBar::heightFor(vp);
    const int16_t margin = compositor::SystemBar::marginXFor(vp);
    const int16_t width = static_cast<int16_t>(vp.w - 2 * margin);
    const int16_t bodyH = static_cast<int16_t>(vp.h - top);
    const bool large = vp.h >= 200 && width >= 340;
    const bool sensor = (st.boardCaps & core::kCapTempHumi) != 0;
    const bool hasRows = st.weather.hasData() && st.weather.forecastCount != 0u;
    const int16_t statusH = large ? 28 : 16;
    const int16_t statusPad = large ? 2 : 2;

    if (!hasRows && !sensor) {
        const core::Rect cur{static_cast<int16_t>(vp.x + margin), static_cast<int16_t>(vp.y + top),
                             width, static_cast<int16_t>(bodyH - statusH - statusPad)};
        const core::Rect status{cur.x, cur.bottom(), width, statusH};
        return {cur, status, {}, {}, -1, large};
    }

    const int16_t leftW = large ? 140 : 100;
    const int16_t divGap = large ? 5 : 3;
    const int16_t divX = static_cast<int16_t>(vp.x + margin + leftW + divGap);
    const int16_t rightX = static_cast<int16_t>(divX + 1 + divGap);
    const int16_t rightW = static_cast<int16_t>(vp.x + margin + width - rightX);

    const core::Rect cur{static_cast<int16_t>(vp.x + margin), static_cast<int16_t>(vp.y + top),
                         leftW, static_cast<int16_t>(bodyH - statusH - statusPad)};
    const core::Rect status{cur.x, cur.bottom(), leftW, statusH};

    core::Rect forecast{};
    core::Rect indoor{};
    if (sensor && hasRows) {
        const int16_t indoorH = large ? 56 : 20;
        indoor = {rightX, static_cast<int16_t>(vp.y + vp.h - indoorH), rightW, indoorH};
        forecast = {rightX, static_cast<int16_t>(vp.y + top), rightW,
                    static_cast<int16_t>(bodyH - indoorH)};
    } else if (hasRows) {
        forecast = {rightX, static_cast<int16_t>(vp.y + top), rightW, bodyH};
    } else if (sensor) {
        indoor = {rightX, static_cast<int16_t>(vp.y + top), rightW, bodyH};
    }
    return {cur, status, forecast, indoor, divX, large};
}

void drawCenteredClipped(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                         int16_t x, int16_t y, int16_t w, const char* text) {
    if (!text || !text[0] || w <= 0) return;
    if (font.measureText(text) <= static_cast<uint16_t>(w)) {
        font.drawTextCentered(canvas, x, y, w, text, true);
    } else {
        font.drawTextEllipsis(canvas, x, y, static_cast<uint16_t>(w), text, true);
    }
}

void drawCurrent(gfx::Canvas& canvas, const gfx::FontRenderer& font, const WeatherLayout& layout,
                 const WeatherSnapshot& w, Lang lang) {
    const core::Rect area = layout.current;
    const int16_t px = font.pixelSize();
    const int16_t cx = static_cast<int16_t>(area.x + area.w / 2);

    if (!w.hasData()) {
        const char* text = tr(lang, StrId::kWeatherNoData);
        const int16_t iconSize = layout.large ? 48 : 24;
        const int16_t gap = layout.large ? 14 : 6;
        const int16_t totalH = static_cast<int16_t>(iconSize + gap + px);
        const int16_t iconY = static_cast<int16_t>(area.y + (area.h - totalH) / 2);
        canvas.drawBitmap1BppScaled(static_cast<int16_t>(cx - iconSize / 2), iconY,
                                    gfx::icons::kWeather24, 24, 24, iconSize, iconSize, true, true);
        drawCenteredClipped(canvas, font, area.x, static_cast<int16_t>(iconY + iconSize + gap),
                            area.w, text);
        return;
    }

    using Size = gfx::DisplayNumeralSize;
    char temp[detail::kTempDigitsCapacity];
    services::WeatherStore::formatTenths(w.tempTenths, temp, sizeof(temp));
    const uint16_t degW = font.measureText(uikit::kUnitCelsius);
    const char* unit = uikit::kUnitCelsius;
    const char* degOnly = "\xC2\xB0";  // UTF-8 degree sign
    const uint16_t shortDegW = font.measureText(degOnly);

    Size size = layout.large ? Size::kMedium200 : Size::kMedium150;
    const char* chosenUnit = degOnly;
    uint16_t unitW = shortDegW;
    if (gfx::measureDisplayNumerals(temp, size) + 1u + unitW > static_cast<uint16_t>(area.w - 2)) {
        size = layout.large ? Size::kMedium150 : Size::kMedium;
        chosenUnit = unit;
        unitW = degW;
    }
    const int16_t digitsW = static_cast<int16_t>(gfx::measureDisplayNumerals(temp, size));
    const int16_t digitsH = gfx::displayNumeralsHeight(size);
    const int16_t iconSize = w.condCode ? (layout.large ? 48 : 24) : 0;

    // Condition + optional range
    const char* condition = w.condCode ? services::i18n::weatherConditionName(lang, w.condCode) : w.condition;
    const bool hasRange = w.minTenths != WeatherSnapshot::kTempUnset && w.maxTenths != WeatherSnapshot::kTempUnset;
    char condLine[40]{};
    if (hasRange) {
        char rng[20];
        INKSLIP_SNPRINTF_P(rng, sizeof(rng), INKSLIP_PSTR("%d/%d%s"),
                           services::WeatherStore::roundTenths(w.minTenths),
                           services::WeatherStore::roundTenths(w.maxTenths),
                           layout.large ? uikit::kUnitCelsius : degOnly);
        INKSLIP_SNPRINTF_P(condLine, sizeof(condLine), INKSLIP_PSTR("%s %s"), condition, rng);
    } else {
        std::snprintf(condLine, sizeof(condLine), "%s", condition);
    }

    // Humidity + wind
    const bool hasHumi = w.humidityPct <= 100u;
    const bool hasWind = w.windScale <= 17u;
    char metricLine[32]{};
    if (hasHumi && hasWind) {
        char windStr[16];
        formatI18n(windStr, sizeof(windStr), tr(lang, StrId::kWeatherWindFmt), "", static_cast<int>(w.windScale));
        if (layout.large) {
            formatI18n(metricLine, sizeof(metricLine), tr(lang, StrId::kWeatherHumiFmt),
                       static_cast<unsigned>(w.humidityPct));
        } else {
            INKSLIP_SNPRINTF_P(metricLine, sizeof(metricLine), INKSLIP_PSTR("%u%%  %s"),
                               static_cast<unsigned>(w.humidityPct), windStr);
        }
    } else if (hasHumi) {
        formatI18n(metricLine, sizeof(metricLine), tr(lang, StrId::kWeatherHumiFmt),
                   static_cast<unsigned>(w.humidityPct));
    } else if (hasWind) {
        formatI18n(metricLine, sizeof(metricLine), tr(lang, StrId::kWeatherWindFmt), "",
                   static_cast<int>(w.windScale));
    }

    // Vertical flow inside the left card
    const int16_t iconY = static_cast<int16_t>(area.y + (layout.large ? 18 : 3));
    if (iconSize) {
        canvas.drawBitmap1BppScaled(static_cast<int16_t>(cx - iconSize / 2), iconY,
                                    weatherIconByCode(w.condCode, true),
                                    24, 24, iconSize, iconSize, true, true);
    }
    const int16_t tempY = static_cast<int16_t>(
        iconSize ? (iconY + iconSize + (layout.large ? 16 : 3))
                 : (area.y + (area.h - digitsH) / 3));
    const int16_t groupW = static_cast<int16_t>(digitsW + 1 + unitW);
    const int16_t tx = static_cast<int16_t>(area.x + (area.w - groupW) / 2);
    gfx::drawDisplayNumerals(canvas, tx, tempY, temp, size);
    font.drawText(canvas, static_cast<int16_t>(tx + digitsW + 1), tempY, chosenUnit, true);

    const int16_t condY = static_cast<int16_t>(tempY + digitsH + (layout.large ? 16 : 3));
    drawCenteredClipped(canvas, font, area.x, condY, area.w, condLine);

    if (layout.large && hasHumi && hasWind) {
        const int16_t humiY = static_cast<int16_t>(condY + px + 14);
        drawCenteredClipped(canvas, font, area.x, humiY, area.w, metricLine);
        char windStr[16];
        formatI18n(windStr, sizeof(windStr), tr(lang, StrId::kWeatherWindFmt), "", static_cast<int>(w.windScale));
        const int16_t windY = static_cast<int16_t>(humiY + px + 10);
        const int16_t windW = static_cast<int16_t>(16 + font.measureText(windStr));
        if (windW <= area.w) {
            const int16_t wx = static_cast<int16_t>(cx - windW / 2);
            canvas.drawBitmap1BppProgmem(wx, static_cast<int16_t>(windY + px / 2 - 8),
                                         gfx::icons::kWind16, 16, 16);
            font.drawText(canvas, static_cast<int16_t>(wx + 16), windY, windStr, true);
        } else {
            drawCenteredClipped(canvas, font, area.x, windY, area.w, windStr);
        }
    } else if (metricLine[0]) {
        const int16_t metricY = static_cast<int16_t>(condY + px + (layout.large ? 14 : 3));
        drawCenteredClipped(canvas, font, area.x, metricY, area.w, metricLine);
    }
}

void drawStatus(gfx::Canvas& canvas, const gfx::FontRenderer& font, core::Rect area,
                const runtime::AppState& st, const services::Config& config, Lang lang) {
    const int16_t px = font.pixelSize();
    const int16_t y = static_cast<int16_t>(area.y + (area.h - px) / 2);
    const bool syncing = st.weatherSync.state == services::WeatherSyncState::kSyncing;
    const bool syncErr = !syncing && st.weatherSync.state == services::WeatherSyncState::kError;
    const bool stale = st.timeValid && st.weather.isStale(st.utcSeconds);

    const char* tag = syncing ? tr(lang, StrId::kWeatherSyncingTag)
                              : (stale ? tr(lang, StrId::kWeatherStaleTag)
                                       : (syncErr ? services::weatherSyncStateTag(services::WeatherSyncState::kError)
                                                  : nullptr));
    if (tag) {
        const bool outlined = !syncing && !stale && syncErr;
        const int16_t tagW = static_cast<int16_t>(font.measureText(tag) + 8);
        const int16_t tx = static_cast<int16_t>(area.x + (area.w - tagW) / 2);
        const int16_t by = static_cast<int16_t>(y - 1);
        const int16_t bh = static_cast<int16_t>(px + 2);
        if (outlined) {
            canvas.drawRect(tx, by, tagW, bh, true);
            font.drawText(canvas, static_cast<int16_t>(tx + 4), y, tag, true);
        } else {
            canvas.fillRect(tx, by, tagW, bh, true);
            font.drawText(canvas, static_cast<int16_t>(tx + 4), y, tag, false);
        }
        return;
    }

    if (st.weather.hasData()) {
        char time[9];
        const bool timed = st.timeValid && st.weather.updatedUtcSec != 0u;
        if (timed) services::formatTime(config, st.weather.updatedUtcSec, time);
        char updated[32];
        formatI18n(updated, sizeof(updated), tr(lang, StrId::kWeatherUpdatedFmt), timed ? time : "--:--");
        drawCenteredClipped(canvas, font, area.x, y, area.w, updated);
    } else {
        drawCenteredClipped(canvas, font, area.x, y, area.w, tr(lang, StrId::kWeatherSyncHint));
    }
}

void drawRangeBar(gfx::Canvas& canvas, int16_t x, int16_t y, int16_t w, int16_t h,
                  int lo, int hi, int gMin, int gMax, bool hasCurrent, int currentTenths) {
    if (w < 6 || h < 3) return;
    const int span = gMax > gMin ? (gMax - gMin) : 1;
    // Dotted baseline track representing the full 3-day span.
    canvas.drawDottedHLine(x, static_cast<int16_t>(y + h / 2), w, 2, true);
    int16_t x1 = static_cast<int16_t>(x + (lo - gMin) * (w - 1) / span);
    int16_t x2 = static_cast<int16_t>(x + (hi - gMin) * (w - 1) / span);
    if (x1 < x) x1 = x;
    if (x2 >= x + w) x2 = static_cast<int16_t>(x + w - 1);
    int16_t barW = static_cast<int16_t>(x2 - x1 + 1);
    if (barW < 4) {
        barW = 4;
        if (x1 + barW > x + w) x1 = static_cast<int16_t>(x + w - barW);
    }
    canvas.fillRect(x1, y, barW, h, true);
    if (hasCurrent) {
        const int curScaled = (currentTenths - gMin * 10) * (w - 1) / (span * 10);
        int16_t cx = static_cast<int16_t>(x + curScaled);
        if (cx < x + 1) cx = static_cast<int16_t>(x + 1);
        if (cx > x + w - 2) cx = static_cast<int16_t>(x + w - 2);
        // White moat + crisp 2px marker shows current temperature inside today's range.
        canvas.fillRect(static_cast<int16_t>(cx - 2), static_cast<int16_t>(y - 1), 4,
                        static_cast<int16_t>(h + 2), false);
        canvas.fillRect(static_cast<int16_t>(cx - 1), y, 2, h, true);
    }
}

void drawForecast(gfx::Canvas& canvas, const gfx::FontRenderer& font, core::Rect area,
                  const WeatherSnapshot& w, bool large, Lang lang) {
    const int16_t px = font.pixelSize();
    const uint8_t rows = w.forecastCount > 3u ? 3u : w.forecastCount;
    if (rows == 0u) return;

    // Global 3-day temperature span for consistent bar scaling across all rows.
    int gMin = w.days[0].lowC;
    int gMax = w.days[0].highC;
    for (uint8_t i = 1u; i < rows; ++i) {
        if (w.days[i].lowC < gMin) gMin = w.days[i].lowC;
        if (w.days[i].highC > gMax) gMax = w.days[i].highC;
    }

    // Reserve fixed right-aligned columns so POP % and Hi° share the exact same vertical rail.
    const char* deg = "\xC2\xB0";
    uint16_t tempColW = font.measureText("-30\xC2\xB0");
    uint16_t loColW = tempColW;
    for (uint8_t i = 0u; i < rows; ++i) {
        char buf[12];
        INKSLIP_SNPRINTF_P(buf, sizeof(buf), INKSLIP_PSTR("%d%s"), static_cast<int>(w.days[i].lowC), deg);
        const uint16_t lw = font.measureText(buf);
        if (lw > loColW) loColW = lw;
        INKSLIP_SNPRINTF_P(buf, sizeof(buf), INKSLIP_PSTR("%d%s"), static_cast<int>(w.days[i].highC), deg);
        const uint16_t hw = font.measureText(buf);
        if (hw > tempColW) tempColW = hw;
    }
    const uint16_t popColW = font.measureText("100%");
    const uint16_t rightColW = tempColW > popColW ? tempColW : popColW;
    const int16_t rightRail = area.right();
    // kDroplet16 ink occupies cols 3..12 (10px wide); offsetting by 14 puts a 2px gap before "100%".
    const int16_t popIconX = static_cast<int16_t>(rightRail - static_cast<int16_t>(rightColW) - 14);
    const int16_t barGap = large ? 6 : 4;
    const int16_t barX = static_cast<int16_t>(area.x + static_cast<int16_t>(loColW) + barGap);
    const int16_t barW = static_cast<int16_t>(rightRail - static_cast<int16_t>(rightColW) - barGap - barX);
    const int16_t barH = large ? 7 : 5;
    const int16_t labelW = large ? 44 : 32;
    const int16_t gap = large ? 5 : 2;

    for (uint8_t i = 0u; i < rows; ++i) {
        const auto& day = w.days[i];
        const int16_t y0 = static_cast<int16_t>(area.y + i * area.h / rows);
        const int16_t y1 = static_cast<int16_t>(area.y + (i + 1) * area.h / rows);
        const int16_t rowH = static_cast<int16_t>(y1 - y0);

        // Line 1: date label, condition icon, condition text, aligned droplet icon + POP %
        const int16_t l1Mid = static_cast<int16_t>(y0 + (large ? (rowH * 30 / 100) : (rowH * 31 / 100)));
        const int16_t l1Y = static_cast<int16_t>(l1Mid - px / 2);
        const char* label = w.dayLabelSlots[i]
                                ? services::i18n::weatherDaySlotName(lang, w.dayLabelSlots[i])
                                : day.label;
        font.drawTextEllipsis(canvas, area.x, l1Y, static_cast<uint16_t>(labelW), label, true);

        int16_t condX = static_cast<int16_t>(area.x + labelW + gap);
        const uint8_t code = w.dayCondCodes[i];
        const char* condition = code ? services::i18n::weatherConditionName(lang, code) : day.cond;
        int16_t condRight = rightRail;
        if (w.dayPopPct[i] <= 100u) {
            char popBuf[8];
            std::snprintf(popBuf, sizeof(popBuf), "%u%%", static_cast<unsigned>(w.dayPopPct[i]));
            const int16_t popTextW = static_cast<int16_t>(font.measureText(popBuf));
            font.drawText(canvas, static_cast<int16_t>(rightRail - popTextW), l1Y, popBuf, true);
            canvas.drawBitmap1BppProgmem(popIconX, static_cast<int16_t>(l1Mid - 8),
                                         gfx::icons::kDroplet16, 16, 16);
            // Ink starts at popIconX + 3.
            condRight = static_cast<int16_t>(popIconX + 3 - gap);
        }
        if (code && condRight - condX >= 16 + gap + px) {
            canvas.drawBitmap1BppProgmem(condX, static_cast<int16_t>(l1Mid - 8),
                                         weatherIconByCode(code, false), 16, 16);
            condX = static_cast<int16_t>(condX + 16 + gap);
        }
        if (condRight > condX) {
            font.drawTextEllipsis(canvas, condX, l1Y, static_cast<uint16_t>(condRight - condX),
                                  condition, true);
        }

        // Line 2: right-aligned low°, aligned temperature range bar, right-aligned high°
        const int16_t l2Mid = static_cast<int16_t>(y0 + (large ? (rowH * 72 / 100) : (rowH * 75 / 100)));
        const int16_t l2Y = static_cast<int16_t>(l2Mid - px / 2);
        char loBuf[12], hiBuf[12];
        INKSLIP_SNPRINTF_P(loBuf, sizeof(loBuf), INKSLIP_PSTR("%d%s"), static_cast<int>(day.lowC), deg);
        INKSLIP_SNPRINTF_P(hiBuf, sizeof(hiBuf), INKSLIP_PSTR("%d%s"), static_cast<int>(day.highC), deg);
        const int16_t loW = static_cast<int16_t>(font.measureText(loBuf));
        const int16_t hiW = static_cast<int16_t>(font.measureText(hiBuf));
        font.drawText(canvas, static_cast<int16_t>(area.x + static_cast<int16_t>(loColW) - loW),
                      l2Y, loBuf, true);
        font.drawText(canvas, static_cast<int16_t>(rightRail - hiW), l2Y, hiBuf, true);

        const bool showCur = (i == 0u) && w.tempTenths != WeatherSnapshot::kTempUnset &&
                             w.tempTenths >= gMin * 10 - 5 && w.tempTenths <= gMax * 10 + 5;
        drawRangeBar(canvas, barX, static_cast<int16_t>(l2Mid - barH / 2), barW, barH,
                     day.lowC, day.highC, gMin, gMax, showCur, w.tempTenths);

        if (i + 1u < rows) {
            canvas.drawDottedHLine(area.x, static_cast<int16_t>(y1 - 1), area.w, 3, true);
        }
    }
}

void drawIndoor(gfx::Canvas& canvas, const gfx::FontRenderer& font, const WeatherLayout& layout,
                const runtime::AppState& st, Lang lang) {
    const core::Rect area = layout.indoor;
    const int16_t px = font.pixelSize();
    const bool hasForecast = !layout.forecast.empty();

    if (!hasForecast) {
        // Vertical centered indoor block when no forecast rows are available.
        const int16_t step = static_cast<int16_t>(area.h / 3);
        const int16_t y0 = static_cast<int16_t>(area.y + (step - px) / 2);
        font.drawTextCentered(canvas, area.x, y0, area.w, tr(lang, StrId::kClockIndoor), true);
        canvas.drawDottedHLine(static_cast<int16_t>(area.x + 12), static_cast<int16_t>(area.y + step - 1),
                               static_cast<int16_t>(area.w - 24), 2, true);
        auto drawRow = [&](int row, const uint8_t* icon, const char* text) {
            const int16_t tw = static_cast<int16_t>(17 + font.measureText(text));
            const int16_t ty = static_cast<int16_t>(y0 + row * step);
            const int16_t x = static_cast<int16_t>(area.x + (area.w - tw) / 2);
            canvas.drawBitmap1BppProgmem(x, static_cast<int16_t>(ty + px / 2 - 8), icon, 16, 16);
            font.drawText(canvas, static_cast<int16_t>(x + 17), ty, text, true);
        };
        if (!st.indoorValid) {
            drawRow(1, gfx::icons::kThermometer16, "--");
            drawRow(2, gfx::icons::kDroplet16, "--");
            return;
        }
        char text[24], temp[detail::kTempDigitsCapacity];
        detail::formatTempDigits(st.indoorTempC, temp, sizeof(temp));
        INKSLIP_SNPRINTF_P(text, sizeof(text), INKSLIP_PSTR("%s%s"), temp, uikit::kUnitCelsius);
        drawRow(1, gfx::icons::kThermometer16, text);
        INKSLIP_SNPRINTF_P(text, sizeof(text), INKSLIP_PSTR("%u%%"), detail::roundedHumidityPct(st.indoorHumiPct));
        drawRow(2, gfx::icons::kDroplet16, text);
        return;
    }

    // Horizontal Swiss Grid indoor footer strip beneath the 3-day forecast.
    canvas.drawHLine(area.x, area.y, area.w, true);
    const bool showRange = layout.large && st.indoorValid && st.indoorRange.hasData();
    const int16_t stripH = showRange ? static_cast<int16_t>(area.h / 2) : area.h;
    const int16_t midY = static_cast<int16_t>(area.y + 1 + (stripH - 1) / 2);
    const int16_t ty = static_cast<int16_t>(midY - px / 2);

    const char* indoorLabel = tr(lang, StrId::kClockIndoor);
    char tempBuf[24] = "--";
    char humiBuf[12] = "--";
    if (st.indoorValid) {
        char temp[detail::kTempDigitsCapacity];
        detail::formatTempDigits(st.indoorTempC, temp, sizeof(temp));
        INKSLIP_SNPRINTF_P(tempBuf, sizeof(tempBuf), INKSLIP_PSTR("%s%s"), temp, uikit::kUnitCelsius);
        INKSLIP_SNPRINTF_P(humiBuf, sizeof(humiBuf), INKSLIP_PSTR("%u%%"),
                           detail::roundedHumidityPct(st.indoorHumiPct));
    }

    font.drawText(canvas, area.x, ty, indoorLabel, true);
    const int16_t humiW = static_cast<int16_t>(font.measureText(humiBuf));
    const int16_t humiTextX = static_cast<int16_t>(area.right() - humiW);
    const int16_t dropIconX = static_cast<int16_t>(humiTextX - 16);  // ink ends at dropIconX + 12 (3px gap)
    font.drawText(canvas, humiTextX, ty, humiBuf, true);
    canvas.drawBitmap1BppProgmem(dropIconX, static_cast<int16_t>(midY - 8),
                                 gfx::icons::kDroplet16, 16, 16);

    const int16_t labelRight = static_cast<int16_t>(area.x + font.measureText(indoorLabel));
    const int16_t tempGroupW = static_cast<int16_t>(14 + font.measureText(tempBuf));
    const int16_t tempAvailLeft = static_cast<int16_t>(labelRight + 4);
    const int16_t tempAvailRight = static_cast<int16_t>(dropIconX + 3 - 4);
    if (tempAvailRight - tempAvailLeft >= tempGroupW) {
        const int16_t startX = static_cast<int16_t>(
            tempAvailLeft + (tempAvailRight - tempAvailLeft - tempGroupW) / 2);
        // kThermometer16 ink spans cols 5..10; shift left by 3 so it sits centered visually.
        canvas.drawBitmap1BppProgmem(static_cast<int16_t>(startX - 3), static_cast<int16_t>(midY - 8),
                                     gfx::icons::kThermometer16, 16, 16);
        font.drawText(canvas, static_cast<int16_t>(startX + 11), ty, tempBuf, true);
    } else {
        drawCenteredClipped(canvas, font, tempAvailLeft, ty,
                            static_cast<int16_t>(tempAvailRight - tempAvailLeft), tempBuf);
    }

    if (showRange) {
        char low[detail::kTempDigitsCapacity], high[detail::kTempDigitsCapacity], rangeText[36];
        detail::formatTempDigits(st.indoorRange.minTemp(), low, sizeof(low));
        detail::formatTempDigits(st.indoorRange.maxTemp(), high, sizeof(high));
        INKSLIP_SNPRINTF_P(rangeText, sizeof(rangeText), INKSLIP_PSTR("%s / %s%s"),
                           low, high, uikit::kUnitCelsius);
        const int16_t ry = static_cast<int16_t>(area.y + stripH + (area.h - stripH - px) / 2);
        drawCenteredClipped(canvas, font, area.x, ry, area.w, rangeText);
    }
}

}  // namespace

// --- WeatherScreen ---
const char* WeatherScreen::barTitle() const {
    return tr(activeLang(config_), StrId::kWeatherTitle);
}

void WeatherScreen::formatBarTitle(char* out, size_t cap) const {
    formatWeatherTitle(out, cap, barTitle(), state_ ? state_->weather.city : nullptr);
}

void WeatherScreen::onEnter(runtime::ScreenContext& ctx) {
    state_ = &ctx.state;
    config_ = &ctx.config;
    lastIndoorGen_ = ctx.state.indoorSampleGen;
    lastWeatherGen_ = ctx.state.weatherGen;
    lastSyncing_ = ctx.state.weatherSync.state == services::WeatherSyncState::kSyncing;
    validTime_ = ctx.state.timeValid;
    lastStale_ = ctx.state.timeValid && ctx.state.weather.isStale(ctx.state.utcSeconds);
    if (ctx.config.weatherSyncEnabled) ctx.commands.push(core::Command::syncWeather(false));
}

void WeatherScreen::onEvent(const core::Event& ev, runtime::ScreenContext& ctx) {
    state_ = &ctx.state;
    config_ = &ctx.config;
    if (ev.type == core::EventType::kTick) {
        const auto& st = ctx.state;
        const bool stale = st.timeValid && st.weather.isStale(st.utcSeconds);
        const bool syncing = st.weatherSync.state == services::WeatherSyncState::kSyncing;
        const bool statusChanged = syncing != lastSyncing_ || (!syncing && stale != lastStale_) ||
                                   (st.timeValid != validTime_ && st.weather.hasData() &&
                                    st.weather.updatedUtcSec != 0u);
        const bool indoorChanged = st.indoorSampleGen != lastIndoorGen_;
        if (st.weatherGen != lastWeatherGen_) {
            ctx.compositor.invalidate(ctx.compositor.contentRect());
        } else if (statusChanged || indoorChanged) {
            const auto layout = weatherLayout(ctx.compositor.viewport(), st);
            if (statusChanged) ctx.compositor.invalidate(layout.status);
            if (indoorChanged && !layout.indoor.empty()) ctx.compositor.invalidate(layout.indoor);
        }
        lastWeatherGen_ = st.weatherGen;
        lastIndoorGen_ = st.indoorSampleGen;
        lastSyncing_ = syncing;
        lastStale_ = stale;
        validTime_ = st.timeValid;
    } else if (ev.type == core::EventType::kAction) {
        if (ev.data.action == core::Action::kBack) {
            ctx.commands.push(core::Command::simple(core::CommandType::kPopScreen));
        } else if (ev.data.action == core::Action::kConfirm) {
            ctx.commands.push(core::Command::replaceApp(core::AppId::kClock));
        } else if (ev.data.action == core::Action::kNext) {
            ctx.commands.push(core::Command::syncWeather(true));
        }
    }
}

void WeatherScreen::render(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                           core::Rect viewport, core::Rect damage) {
    if (!state_ || !config_) return;
    const auto lang = activeLang(config_);
    const auto layout = weatherLayout(viewport, *state_);
    const uint8_t prevPx = font.targetPixelSize();
    font.setTargetPixelSize(layout.large ? 16 : 12);

    if (layout.current.intersects(damage)) {
        drawCurrent(canvas, font, layout, state_->weather, lang);
    }
    if (layout.status.intersects(damage)) {
        drawStatus(canvas, font, layout.status, *state_, *config_, lang);
    }
    if (layout.dividerX >= 0) {
        const int16_t top = compositor::SystemBar::heightFor(viewport);
        const int16_t inset = layout.large ? 8 : 3;
        const core::Rect divRect{layout.dividerX, static_cast<int16_t>(viewport.y + top + inset),
                                 1, static_cast<int16_t>(viewport.h - top - inset * 2)};
        if (divRect.intersects(damage)) {
            canvas.drawVLine(divRect.x, divRect.y, divRect.h, true);
        }
    }
    if (!layout.forecast.empty() && layout.forecast.intersects(damage)) {
        drawForecast(canvas, font, layout.forecast, state_->weather, layout.large, lang);
    }
    if (!layout.indoor.empty() && layout.indoor.intersects(damage)) {
        drawIndoor(canvas, font, layout, *state_, lang);
    }

    font.setTargetPixelSize(prevPx);
}

}  // namespace apps
