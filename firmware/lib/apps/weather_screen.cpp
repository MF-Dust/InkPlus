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
            out[len - 1u] = '\0';  // dangling lead byte at buffer end
        }
    } else {
        std::snprintf(out, cap, "%s", title);
    }
}

// A sensor sample must damage exactly the same column that render() draws.
struct WeatherLayout {
    core::Rect current;
    core::Rect band;
    core::Rect forecast;
    core::Rect indoor;
    bool large;
};

WeatherLayout weatherLayout(core::Rect vp, const runtime::AppState& st) {
    const int16_t top = compositor::SystemBar::heightFor(vp);
    const int16_t margin = compositor::SystemBar::marginXFor(vp);
    const int16_t width = vp.w - 2 * margin;
    const bool large = vp.h >= 200 && width >= 340;
    const int16_t bandH = large ? 34 : 18;
    const int16_t available = vp.h - top - bandH;
    // Leave a white pixel above each 16 px icon, including the first row below the rule.
    const int16_t lowerH = large ? available / 2 : 3 * 18;
    const bool sensor = (st.boardCaps & core::kCapTempHumi) != 0;
    const bool hasRows = st.weather.hasData() && st.weather.forecastCount != 0;
    core::Rect current{static_cast<int16_t>(vp.x + margin), static_cast<int16_t>(vp.y + top),
                       width, static_cast<int16_t>(available - lowerH)};
    if (!hasRows && !sensor) current.y += lowerH / 2;
    const core::Rect band{current.x, current.bottom(), width, bandH};
    const core::Rect lower{current.x, band.bottom(), width, lowerH};
    core::Rect forecast = hasRows ? lower : core::Rect{};
    core::Rect indoor{};
    if (sensor) {
        indoor = lower;
        if (hasRows) {
            indoor.w = large ? 116 : 68;
            indoor.x = forecast.right() - indoor.w;
            forecast.w -= indoor.w + margin;
        }
    }
    return {current, band, forecast, indoor, large};
}

void drawCurrent(gfx::Canvas& canvas, const gfx::FontRenderer& font, const WeatherLayout& layout,
                 const WeatherSnapshot& w, Lang lang) {
    const core::Rect area = layout.current;
    const int16_t mid = area.y + area.h / 2;
    const int16_t px = font.pixelSize();
    if (!w.hasData()) {
        const char* text = tr(lang, StrId::kWeatherNoData);
        const int16_t x = area.x + (area.w - 32 - font.measureText(text)) / 2;
        canvas.drawBitmap1BppProgmem(x, mid - 12, gfx::icons::kWeather24, 24, 24);
        font.drawText(canvas, x + 32, mid - px / 2, text, true);
        return;
    }

    using Size = gfx::DisplayNumeralSize;
    const auto size = layout.large ? Size::kMedium200 : (area.w >= 270 && area.h >= 44 ? Size::kMedium150 : Size::kMedium);
    char temp[detail::kTempDigitsCapacity];
    services::WeatherStore::formatTenths(w.tempTenths, temp, sizeof(temp));
    const int16_t digits = gfx::measureDisplayNumerals(temp, size);
    const int16_t height = gfx::displayNumeralsHeight(size);
    const int16_t icon = w.condCode ? (layout.large ? 48 : 24) : 0;
    const int16_t gap = layout.large ? 10 : 5;
    const int16_t groupW = digits + 2 + font.measureText(uikit::kUnitCelsius) + (icon ? gap + icon : 0);
    const int16_t side = (area.w - groupW) / 2;
    const int16_t x = area.x + side;
    const int16_t y = mid - height / 2;
    gfx::drawDisplayNumerals(canvas, x, y, temp, size);
    font.drawText(canvas, x + digits + 2, y, uikit::kUnitCelsius, true);
    if (icon) {
        canvas.drawBitmap1BppScaled(x + groupW - icon, mid - icon / 2, weatherIconByCode(w.condCode, true),
                                   24, 24, icon, icon, true, true);
    }
    if (side <= gap) return;

    const auto* condition = w.condCode ? services::i18n::weatherConditionName(lang, w.condCode) : w.condition;
    const int16_t line = mid - px / 2;
    const int16_t offset = layout.large ? 17 : 9;
    const bool range = w.minTenths != WeatherSnapshot::kTempUnset && w.maxTenths != WeatherSnapshot::kTempUnset;
    font.drawTextCentered(canvas, area.x, line - (range ? offset : 0), side - gap, condition, true);
    char text[24];
    if (range) {
        INKSLIP_SNPRINTF_P(text, sizeof(text), INKSLIP_PSTR("%d/%d%s"),
                           services::WeatherStore::roundTenths(w.minTenths),
                           services::WeatherStore::roundTenths(w.maxTenths), uikit::kUnitCelsius);
        font.drawTextCentered(canvas, area.x, line + offset, side - gap, text, true);
    }
    const int16_t right = area.right() - side + gap;
    const bool humidity = w.humidityPct <= 100u;
    const bool wind = w.windScale <= 17u;
    if (humidity) {
        formatI18n(text, sizeof(text), tr(lang, StrId::kWeatherHumiFmt), static_cast<unsigned>(w.humidityPct));
        font.drawTextCentered(canvas, right, line - (wind ? offset : 0), side - gap, text, true);
    }
    if (wind) {
        formatI18n(text, sizeof(text), tr(lang, StrId::kWeatherWindFmt), "", static_cast<int>(w.windScale));
        const int16_t windW = 16 + font.measureText(text);
        const int16_t windY = line + (humidity ? offset : 0);
        if (windW <= side - gap) {
            const int16_t windX = right + (side - gap - windW) / 2;
            canvas.drawBitmap1BppProgmem(windX, windY + px / 2 - 8, gfx::icons::kWind16, 16, 16);
            font.drawText(canvas, windX + 16, windY, text, true);
        } else {
            font.drawTextCentered(canvas, right, windY, side - gap, text, true);
        }
    }
}

void drawBand(gfx::Canvas& canvas, const gfx::FontRenderer& font, core::Rect band,
              const runtime::AppState& st, const services::Config& config, Lang lang) {
    canvas.drawHLine(band.x, band.y, band.w, true);
    canvas.drawHLine(band.x, band.bottom() - 1, band.w, true);
    const int16_t px = font.pixelSize();
    const int16_t y = band.y + (band.h - px) / 2;
    const bool syncing = st.weatherSync.state == services::WeatherSyncState::kSyncing;
    const bool syncErr = !syncing && st.weatherSync.state == services::WeatherSyncState::kError;
    const bool stale = st.timeValid && st.weather.isStale(st.utcSeconds);
    const char* tag = syncing ? tr(lang, StrId::kWeatherSyncingTag)
                             : (stale ? tr(lang, StrId::kWeatherStaleTag)
                                      : (syncErr ? services::weatherSyncStateTag(services::WeatherSyncState::kError)
                                                 : nullptr));
    const bool outlined = !syncing && !stale && syncErr;
    const int16_t tagW = tag ? font.measureText(tag) + 8 : 0;
    char updated[32];
    updated[0] = '\0';
    if (st.weather.hasData()) {
        char time[9];
        const bool timed = st.timeValid && st.weather.updatedUtcSec != 0;
        if (timed) services::formatTime(config, st.weather.updatedUtcSec, time);
        formatI18n(updated, sizeof(updated), tr(lang, StrId::kWeatherUpdatedFmt), timed ? time : "--:--");
    } else if (!syncing && !syncErr) {
        font.drawTextCentered(canvas, band.x, y, band.w, tr(lang, StrId::kWeatherSyncHint), true);
        return;
    }
    const int16_t textW = font.measureText(updated);
    const int16_t gap = tag && textW ? px : 0;
    const int16_t x = band.x + (band.w - textW - gap - tagW) / 2;
    if (textW) font.drawText(canvas, x, y, updated, true);
    if (tag) {
        const int16_t tx = x + textW + gap;
        if (outlined) {
            canvas.drawRect(tx, y - 1, tagW, px + 2, true);
            font.drawText(canvas, tx + 4, y, tag, true);
        } else {
            canvas.fillRect(tx, y - 1, tagW, px + 2, true);
            font.drawText(canvas, tx + 4, y, tag, false);
        }
    }
}

void drawForecast(gfx::Canvas& canvas, const gfx::FontRenderer& font, core::Rect area,
                  const WeatherSnapshot& w, Lang lang) {
    const int16_t px = font.pixelSize();
    const int16_t gap = px == 12 ? 4 : 8;
    const int16_t labelW = area.w / 5;
    const int16_t rows = w.forecastCount > 3u ? 3 : w.forecastCount;
    for (int16_t i = 0; i < rows; ++i) {
        const auto& day = w.days[i];
        const int16_t bottom = area.y + (i + 1) * area.h / rows;
        const int16_t mid = area.y + (2 * i + 1) * area.h / (2 * rows);
        const int16_t y = mid - px / 2;
        const char* label = w.dayLabelSlots[i] ? services::i18n::weatherDaySlotName(lang, w.dayLabelSlots[i])
                                               : day.label;
        font.drawTextEllipsis(canvas, area.x, y, labelW, label, true);

        // Reserve the numeric fields from the right before fitting a long condition.
        char text[20];
        INKSLIP_SNPRINTF_P(text, sizeof(text), INKSLIP_PSTR("%d/%d%s"),
                           static_cast<int>(day.lowC), static_cast<int>(day.highC), uikit::kUnitCelsius);
        int16_t left = area.x + labelW + gap;
        int16_t right = area.right() - font.measureText(text);
        if (right >= left) font.drawText(canvas, right, y, text, true);
        if (w.dayPopPct[i] <= 100u) {
            formatI18n(text, sizeof(text), tr(lang, StrId::kWeatherPopFmt), static_cast<unsigned>(w.dayPopPct[i]));
            const int16_t popX = right - gap - font.measureText(text);
            if (popX >= left + 2 * px) {
                font.drawText(canvas, popX, y, text, true);
                right = popX;
            }
        }
        const uint8_t code = w.dayCondCodes[i];
        const char* condition = code ? services::i18n::weatherConditionName(lang, code) : day.cond;
        if (code && right - left >= 16 + 2 * gap + 2 * px) {
            canvas.drawBitmap1BppProgmem(left, mid - 8, weatherIconByCode(code, false), 16, 16);
            left += 16 + gap;
        }
        if (right - gap > left) {
            font.drawTextEllipsis(canvas, left, y, right - gap - left, condition, true);
        }
        if (i + 1 < rows) canvas.drawDottedHLine(area.x, bottom - 1, area.w, 3, true);
    }
}

void drawIndoor(gfx::Canvas& canvas, const gfx::FontRenderer& font, const WeatherLayout& layout,
                const runtime::AppState& st, Lang lang) {
    const auto area = layout.indoor;
    const int16_t px = font.pixelSize();
    if (layout.forecast.w) canvas.drawVLine(area.x, area.y + 3, area.h - 6, true);
    const bool extremes = layout.large && st.indoorValid && st.indoorRange.hasData();
    const int16_t step = area.h / (extremes ? 4 : 3);
    const int16_t y = area.y + (step - px) / 2;
    font.drawTextCentered(canvas, area.x, y, area.w, tr(lang, StrId::kClockIndoor), true);
    if (!extremes && area.w > 16) {
        canvas.drawDottedHLine(static_cast<int16_t>(area.x + 8), static_cast<int16_t>(area.y + step - 1),
                               static_cast<int16_t>(area.w - 16), 2, true);
    }

    auto reading = [&](int16_t row, const uint8_t* icon, const char* text) {
        const int16_t width = 17 + font.measureText(text);
        const int16_t ty = y + row * step;
        if (width <= area.w) {
            const int16_t x = area.x + (area.w - width) / 2;
            canvas.drawBitmap1BppProgmem(x, ty + px / 2 - 8, icon, 16, 16);
            font.drawText(canvas, x + 17, ty, text, true);
        } else {
            font.drawTextCentered(canvas, area.x + 2, ty, area.w - 2, text, true);
        }
    };
    if (!st.indoorValid) {
        reading(1, gfx::icons::kThermometer16, "--");
        reading(2, gfx::icons::kDroplet16, "--");
        return;
    }
    char text[24];
    char temp[detail::kTempDigitsCapacity];
    detail::formatTempDigits(st.indoorTempC, temp, sizeof(temp));
    INKSLIP_SNPRINTF_P(text, sizeof(text), INKSLIP_PSTR("%s%s"), temp, uikit::kUnitCelsius);
    reading(1, gfx::icons::kThermometer16, text);
    INKSLIP_SNPRINTF_P(text, sizeof(text), INKSLIP_PSTR("%u%%"), detail::roundedHumidityPct(st.indoorHumiPct));
    reading(2, gfx::icons::kDroplet16, text);
    if (extremes) {
        char low[detail::kTempDigitsCapacity], high[detail::kTempDigitsCapacity];
        detail::formatTempDigits(st.indoorRange.minTemp(), low, sizeof(low));
        detail::formatTempDigits(st.indoorRange.maxTemp(), high, sizeof(high));
        INKSLIP_SNPRINTF_P(text, sizeof(text), INKSLIP_PSTR("%s/%s%s"), low, high, uikit::kUnitCelsius);
        font.drawTextCentered(canvas, area.x + 2, y + 3 * step, area.w - 2, text, true);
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
        const bool bandChanged = syncing != lastSyncing_ || (!syncing && stale != lastStale_) ||
                                 (st.timeValid != validTime_ && st.weather.hasData() && st.weather.updatedUtcSec);
        const bool indoorChanged = st.indoorSampleGen != lastIndoorGen_;
        if (st.weatherGen != lastWeatherGen_) {
            ctx.compositor.invalidate(ctx.compositor.contentRect());
        } else if (bandChanged || indoorChanged) {
            const auto layout = weatherLayout(ctx.compositor.viewport(), st);
            if (bandChanged) ctx.compositor.invalidate(layout.band);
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

    if (layout.current.intersects(damage)) drawCurrent(canvas, font, layout, state_->weather, lang);
    if (layout.band.intersects(damage)) drawBand(canvas, font, layout.band, *state_, *config_, lang);
    if (!layout.forecast.empty() && layout.forecast.intersects(damage)) {
        drawForecast(canvas, font, layout.forecast, state_->weather, lang);
    }
    if (!layout.indoor.empty() && layout.indoor.intersects(damage)) {
        drawIndoor(canvas, font, layout, *state_, lang);
    }

    font.setTargetPixelSize(prevPx);
}

}  // namespace apps
