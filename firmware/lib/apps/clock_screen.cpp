#include "utility_screens.h"
#include "utility_screens_internal.h"

#include <cstdio>

#include "display_numerals.h"
#include "display_time.h"
#include "lunar_calendar.h"
#include "progmem.h"
#include "system_bar.h"

namespace apps {

namespace {
using detail::activeLang;
using detail::formatTempDigits;
using detail::formatUtcZone;
using gfx::DisplayNumeralSize;
using services::i18n::StrId;
using services::i18n::tr;

const char* localizedLunarFestival(services::i18n::Lang lang, services::LunarFestivalId fest) {
    using services::i18n::LunarFestival;
    switch (fest) {
        case services::LunarFestivalId::kEve:
            return services::i18n::lunarFestivalName(lang, LunarFestival::kEve);
        case services::LunarFestivalId::kSpring:
            return services::i18n::lunarFestivalName(lang, LunarFestival::kSpring);
        case services::LunarFestivalId::kLantern:
            return services::i18n::lunarFestivalName(lang, LunarFestival::kLantern);
        case services::LunarFestivalId::kDragonBoat:
            return services::i18n::lunarFestivalName(lang, LunarFestival::kDragonBoat);
        case services::LunarFestivalId::kQixi:
            return services::i18n::lunarFestivalName(lang, LunarFestival::kQixi);
        case services::LunarFestivalId::kMidAutumn:
            return services::i18n::lunarFestivalName(lang, LunarFestival::kMidAutumn);
        case services::LunarFestivalId::kDoubleNinth:
            return services::i18n::lunarFestivalName(lang, LunarFestival::kDoubleNinth);
        default:
            return nullptr;
    }
}

// Render and invalidate exactly the same digit cells and caption columns.
struct ClockLayout {
    core::Rect time;
    core::Rect calendar;
    core::Rect outdoor;
    core::Rect indoor;
    DisplayNumeralSize size;
    bool large;
};

ClockLayout clockLayout(core::Rect viewport, bool minimal, const runtime::AppState& state) {
    const int16_t top = static_cast<int16_t>(viewport.y + compositor::SystemBar::heightFor(viewport));
    const int16_t margin = compositor::SystemBar::marginXFor(viewport);
    const int16_t width = static_cast<int16_t>(viewport.w - 2 * margin);
    const int16_t x = static_cast<int16_t>(viewport.x + margin);
    const bool large = viewport.h >= 200 && width >= 340;
    const int16_t lineH = large ? 24 : (minimal ? 16 : 14);
    const int16_t bodyH = static_cast<int16_t>(viewport.bottom() - top);
    const int16_t available = static_cast<int16_t>(bodyH - (minimal ? 1 : 2) * lineH);

    using Size = DisplayNumeralSize;
    const auto preferred = large ? (minimal ? Size::kLarge238 : Size::kLarge225)
                                 : (minimal ? Size::kLarge175 : Size::kLarge160);
    // Fit the full time, even while the narrower "--:--" placeholder is visible.
    const Size sizes[] = {preferred, Size::kLarge150, Size::kLarge, Size::kMedium};
    Size size;
    int16_t timeW, timeH;
    for (Size candidate : sizes) {
        size = candidate;
        timeW = static_cast<int16_t>(gfx::measureDisplayNumerals("00:00", size));
        timeH = gfx::displayNumeralsHeight(size);
        if (timeW <= width && timeH + 6 <= available) break;
    }
    if (!state.timeValid) timeW = static_cast<int16_t>(gfx::measureDisplayNumerals("--:--", size));

    // Minimal mode groups the date with the digits. Reserve a little more
    // room between rows on compact displays by reducing the outside padding.
    const int16_t spare = static_cast<int16_t>(available - timeH);
    const int16_t pad = minimal ? (spare - spare / 4) / 2 : (large ? spare / 4 : 2);
    const int16_t lowerY = static_cast<int16_t>(viewport.bottom() - pad - lineH);
    int16_t timeY = static_cast<int16_t>(top + (minimal ? pad : (bodyH - timeH) / 2));
    // Avoid an extra 8-row refresh band on every minute change when the
    // aligned start is within two pixels and still leaves a caption gap.
    const int16_t alignedY = static_cast<int16_t>(viewport.y + ((timeY - viewport.y + 7) & ~7));
    if (alignedY - timeY <= 2 && alignedY + timeH + 2 <= lowerY) timeY = alignedY;
    ClockLayout layout{
        {static_cast<int16_t>(x + (width - timeW) / 2), timeY, timeW, timeH},
        {x, static_cast<int16_t>(minimal ? lowerY : top + pad), width, lineH},
        {}, {}, size, large};
    if (!minimal) {
        layout.outdoor = {x, lowerY, width, lineH};
        if (state.boardCaps & core::kCapTempHumi) {
            const int16_t column = static_cast<int16_t>((width - (large ? 16 : 12)) / 2);
            layout.outdoor.w = column;
            layout.indoor = {static_cast<int16_t>(x + width - column), lowerY, column, lineH};
        }
    }
    return layout;
}

core::Rect minuteBounds(const ClockLayout& layout, bool oneDigit) {
    const int16_t changed = static_cast<int16_t>(gfx::measureDisplayNumerals(oneDigit ? "0" : "00", layout.size));
    return {static_cast<int16_t>(layout.time.right() - changed), layout.time.y, changed, layout.time.h};
}

void drawCenteredLine(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                      core::Rect area, const char* text) {
    const int16_t y = static_cast<int16_t>(area.y + (area.h - font.pixelSize()) / 2);
    font.drawTextCentered(canvas, area.x, y, area.w, text, true);
}

bool staleWeather(const runtime::AppState& state) {
    return state.timeValid && state.weather.isStale(state.utcSeconds);
}

void formatOutdoor(char* out, size_t cap, const runtime::AppState& state, services::i18n::Lang lang) {
    const auto& weather = state.weather;
    if (weather.hasData()) {
        char temp[detail::kTempDigitsCapacity];
        services::WeatherStore::formatTenths(weather.tempTenths, temp, sizeof(temp));
        const char* condition = weather.condCode
                                    ? services::i18n::weatherConditionName(lang, weather.condCode)
                                    : weather.condition;
        const auto label = staleWeather(state) ? StrId::kWeatherStaleTag : StrId::kClockOutdoor;
        INKSLIP_SNPRINTF_P(out, cap, INKSLIP_PSTR("%s %s%s %s"),
                           tr(lang, label), temp, uikit::kUnitCelsius, condition);
    } else {
        INKSLIP_SNPRINTF_P(out, cap, INKSLIP_PSTR("%s"), tr(lang, StrId::kClockToWeatherHint));
    }
}

void formatIndoor(char* out, size_t cap, const runtime::AppState& state, services::i18n::Lang lang) {
    if (state.indoorValid) {
        char temp[detail::kTempDigitsCapacity];
        formatTempDigits(state.indoorTempC, temp, sizeof(temp));
        INKSLIP_SNPRINTF_P(out, cap, INKSLIP_PSTR("%s %s%s %u%%"),
                           tr(lang, StrId::kClockIndoor), temp, uikit::kUnitCelsius,
                           detail::roundedHumidityPct(state.indoorHumiPct));
    } else {
        INKSLIP_SNPRINTF_P(out, cap, INKSLIP_PSTR("%s --"),
                           tr(lang, StrId::kClockIndoor));
    }
}

}  // namespace

void ClockScreen::refreshCalendar() {
    const auto lang = activeLang(config_);
    lunar_[0] = '\0';
    lastDay_ = 0;
    if (!state_->timeValid) {
        INKSLIP_SNPRINTF_P(headerTitle_, sizeof(headerTitle_), INKSLIP_PSTR("%s"), tr(lang, StrId::kClockTitle));
        return;
    }
    const auto utc = telemetry::DateTime::fromSeconds(state_->utcSeconds);
    const int16_t offset = services::displayOffset(*config_, utc);
    const auto dt = telemetry::shifted(utc, offset);
    lastDay_ = dt.day;
    lastHour_ = dt.hour;
    lastMinuteTens_ = dt.minute / 10;
    char zone[16];
    formatUtcZone(zone, sizeof(zone), offset);
    char time[9];
    services::formatTime(*config_, state_->utcSeconds, time);
    INKSLIP_SNPRINTF_P(headerTitle_, sizeof(headerTitle_), INKSLIP_PSTR("%s - %s%s%s"),
                       tr(lang, StrId::kClockTitle), zone, time[6] ? "  " : "", time + 6);
    if (services::i18n::localeShowLunar(lang)) {
        const services::LunarDate ld = services::gregorianToLunar(dt);
        if (ld.valid) {
            services::formatLunarWith(
                ld, lunar_, sizeof(lunar_), services::i18n::lunarLeapPrefix(lang),
                localizedLunarFestival(lang, services::lunarFestivalOf(ld)),
                services::i18n::lunarMonthName(lang, ld.month),
                services::i18n::lunarDayName(lang, ld.day));
        }
    }
}

const char* ClockScreen::barTitle() const {
    return headerTitle_[0] ? headerTitle_
                           : services::i18n::tr(activeLang(config_), services::i18n::StrId::kClockTitle);
}

void ClockScreen::onEnter(runtime::ScreenContext& ctx) {
    state_ = &ctx.state;
    config_ = &ctx.config;
    validTime_ = ctx.state.timeValid;
    lastCleanMinute_ = lastMinute_ = static_cast<uint32_t>(ctx.state.utcSeconds / 60ULL);
    lastIndoorGen_ = ctx.state.indoorSampleGen;
    lastWeatherGen_ = ctx.state.weatherGen;
    lastStale_ = staleWeather(ctx.state);
    refreshCalendar();
    if (ctx.config.autoTimeSyncEnabled) {
        ctx.commands.push(core::Command::simple(core::CommandType::kSyncTime));
    }
    if (ctx.config.weatherSyncEnabled) ctx.commands.push(core::Command::syncWeather(false));
}

void ClockScreen::onEvent(const core::Event& ev, runtime::ScreenContext& ctx) {
    state_ = &ctx.state;
    config_ = &ctx.config;
    if (ev.type == core::EventType::kTick) {
        const auto& state = ctx.state;
        const uint32_t minute = static_cast<uint32_t>(state.utcSeconds / 60ULL);
        const bool timeChanged = validTime_ != state.timeValid || (state.timeValid && minute != lastMinute_);
        const bool stale = staleWeather(state);
        const bool indoorChanged = lastIndoorGen_ != state.indoorSampleGen;
        const bool weatherChanged = lastWeatherGen_ != state.weatherGen || lastStale_ != stale;
        if (!timeChanged && !indoorChanged && !weatherChanged) return;

        const auto layout = clockLayout(ctx.compositor.viewport(), ctx.config.clockMinimalEnabled, state);
        if (timeChanged) {
            const bool clean = minute < lastCleanMinute_ ||
                               (minute - lastCleanMinute_) >= ctx.config.clockFullCleanMinutes;
            const uint8_t previousDay = lastDay_;
            const uint8_t previousHour = lastHour_;
            const uint8_t previousTens = lastMinuteTens_;
            validTime_ = state.timeValid;
            lastMinute_ = minute;
            if (clean) lastCleanMinute_ = minute;
            refreshCalendar();
            if (clean || previousDay != lastDay_) {
                ctx.compositor.invalidateFull(clean);
            } else if (previousHour == lastHour_) {
                ctx.compositor.invalidate(minuteBounds(layout, previousTens == lastMinuteTens_));
            } else {
                ctx.compositor.invalidate(layout.time);
            }
        }
        // AppRuntime already compares the displayed precision and validity.
        if (indoorChanged) ctx.compositor.invalidate(layout.indoor);
        if (weatherChanged) ctx.compositor.invalidate(layout.outdoor);
        lastIndoorGen_ = state.indoorSampleGen;
        lastWeatherGen_ = state.weatherGen;
        lastStale_ = stale;
    } else if (ev.type == core::EventType::kAction) {
        if (ev.data.action == core::Action::kBack) {
            ctx.commands.push(core::Command::simple(core::CommandType::kPopScreen));
        } else if (ev.data.action == core::Action::kPrev) {
            ctx.config.clockMinimalEnabled = !ctx.config.clockMinimalEnabled;
            ctx.commands.push(core::Command::simple(core::CommandType::kSaveConfig));
            ctx.compositor.invalidateFull(false);
        } else if (ev.data.action == core::Action::kNext) {
            const auto lang = activeLang(config_);
            if (!ctx.config.wifiSsid[0]) {
                ctx.compositor.showToast(tr(lang, StrId::kWeatherErrNoWifi), ctx.state.nowMs);
            } else {
                ctx.compositor.showToast(tr(lang, StrId::kClockSyncing), ctx.state.nowMs, 1800u);
            }
            auto cmd = core::Command::simple(core::CommandType::kSyncTime);
            cmd.arg16 = 1;
            ctx.commands.push(cmd);
        } else if (ev.data.action == core::Action::kConfirm) {
            // In-place toggle between Clock and Weather (ADR-0022).
            ctx.commands.push(core::Command::replaceApp(core::AppId::kWeather));
        }
    }
}

void ClockScreen::render(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                         core::Rect viewport, core::Rect damage) {
    if (!state_ || !config_) return;
    const auto lang = activeLang(config_);
    const auto layout = clockLayout(viewport, config_->clockMinimalEnabled, *state_);
    if (layout.time.intersects(damage)) {
        char time[9] = "--:--";
        if (state_->timeValid) {
            services::formatTime(*config_, state_->utcSeconds, time);
            time[5] = '\0';  // 12-hour AM/PM suffix lives in SystemBar.
        }
        gfx::drawDisplayNumerals(canvas, layout.time.x, layout.time.y, time, layout.size);
    }

    const uint8_t prevPx = font.targetPixelSize();
    font.setTargetPixelSize(layout.large ? 16 : 12);
    if (layout.calendar.intersects(damage)) {
        char date[16] = "--";
        const char* weekday = "--";
        if (state_->timeValid) {
            const auto dt = services::localTime(*config_, state_->utcSeconds);
            INKSLIP_SNPRINTF_P(date, sizeof(date), INKSLIP_PSTR("%04u-%02u-%02u"),
                               static_cast<unsigned>(dt.year), static_cast<unsigned>(dt.month),
                               static_cast<unsigned>(dt.day));
            weekday = services::i18n::weekdayName(lang, dt.weekday());
        }
        char calendar[64]{};
        INKSLIP_SNPRINTF_P(calendar, sizeof(calendar), INKSLIP_PSTR("%s  %s%s%s"),
                           date, weekday, lunar_[0] ? "  " : "", lunar_);
        drawCenteredLine(canvas, font, layout.calendar, calendar);
    }

    char summary[64];
    if (layout.outdoor.intersects(damage)) {
        formatOutdoor(summary, sizeof(summary), *state_, lang);
        drawCenteredLine(canvas, font, layout.outdoor, summary);
    }
    if (layout.indoor.intersects(damage)) {
        formatIndoor(summary, sizeof(summary), *state_, lang);
        drawCenteredLine(canvas, font, layout.indoor, summary);
    }

    font.setTargetPixelSize(prevPx);
}

}  // namespace apps
