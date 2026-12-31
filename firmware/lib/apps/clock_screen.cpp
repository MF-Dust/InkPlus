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

// The display and minute damage calculations must use the same face bounds.
struct ClockLayout {
    core::Rect face;
    core::Rect line1;  // Calendar line (date, weekday, lunar)
    core::Rect line2;  // Optional outdoor + indoor summary line (empty in minimal mode)
    bool large;
};

ClockLayout clockLayout(core::Rect viewport, bool minimal) {
    const int16_t top = compositor::SystemBar::heightFor(viewport);
    const int16_t margin = compositor::SystemBar::marginXFor(viewport);
    const int16_t width = static_cast<int16_t>(viewport.w - 2 * margin);
    const int16_t x = static_cast<int16_t>(viewport.x + margin);
    const bool large = viewport.h >= 200 && width >= 340;

    if (minimal) {
        const int16_t lineH = large ? 22 : 16;
        const int16_t footerH = large ? 58 : 24;
        const int16_t faceH = static_cast<int16_t>(viewport.h - top - footerH);
        const int16_t l1y = static_cast<int16_t>(viewport.y + top + faceH + (footerH - lineH) / 2);
        return {{x, static_cast<int16_t>(viewport.y + top), width, faceH},
                {x, l1y, width, lineH},
                {},
                large};
    }

    const int16_t lineH = large ? 22 : 14;
    const int16_t gap = large ? 10 : 2;
    const int16_t bottomPad = large ? 20 : 4;
    const int16_t footerH = static_cast<int16_t>(lineH * 2 + gap + bottomPad);
    const int16_t faceH = static_cast<int16_t>(viewport.h - top - footerH);
    const int16_t l1y = static_cast<int16_t>(viewport.y + top + bottomPad / 2);
    const int16_t faceY = static_cast<int16_t>(l1y + lineH + gap / 2);
    const int16_t l2y = static_cast<int16_t>(faceY + faceH + gap / 2);
    return {{x, faceY, width, faceH},
            {x, l1y, width, lineH},
            {x, l2y, width, lineH},
            large};
}

DisplayNumeralSize clockSize(const ClockLayout& layout, const char* time) {
    const auto preferred = layout.large ? DisplayNumeralSize::kLarge200 : DisplayNumeralSize::kLarge150;
    if (gfx::measureDisplayNumerals(time, preferred) <= layout.face.w) return preferred;
    return gfx::measureDisplayNumerals(time, DisplayNumeralSize::kLarge) <= layout.face.w
               ? DisplayNumeralSize::kLarge
               : DisplayNumeralSize::kMedium;
}

core::Rect minuteBounds(const ClockLayout& layout, bool oneDigit) {
    // Display numerals have equal digit advances; match the renderer's exact centering.
    const auto& face = layout.face;
    const auto size = clockSize(layout, "00:00");
    const int16_t height = gfx::displayNumeralsHeight(size);
    const int16_t width = static_cast<int16_t>(gfx::measureDisplayNumerals("00:00", size));
    const int16_t changed = static_cast<int16_t>(gfx::measureDisplayNumerals(oneDigit ? "0" : "00", size));
    const int16_t x = static_cast<int16_t>(face.x + (face.w - width) / 2 + width - changed);
    const int16_t y = static_cast<int16_t>(face.y + (face.h - height) / 2);
    return {x, y, changed, height};
}

void drawCenteredLine(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                      core::Rect area, const char* text) {
    if (!text || !text[0] || area.empty()) return;
    const int16_t y = static_cast<int16_t>(area.y + (area.h - font.pixelSize()) / 2);
    if (font.measureText(text) <= static_cast<uint16_t>(area.w)) {
        font.drawTextCentered(canvas, area.x, y, area.w, text, true);
    } else {
        font.drawTextEllipsis(canvas, area.x, y, static_cast<uint16_t>(area.w), text, true);
    }
}

bool staleWeather(const runtime::AppState& state) {
    return state.timeValid && state.weather.isStale(state.utcSeconds);
}

void formatEnvLine(char* out, size_t cap, const runtime::AppState& state, services::i18n::Lang lang) {
    const auto& weather = state.weather;
    char outdoor[64]{};
    if (weather.hasData()) {
        char temp[detail::kTempDigitsCapacity];
        services::WeatherStore::formatTenths(weather.tempTenths, temp, sizeof(temp));
        const char* condition = weather.condCode
                                    ? services::i18n::weatherConditionName(lang, weather.condCode)
                                    : weather.condition;
        const auto label = staleWeather(state) ? StrId::kWeatherStaleTag : StrId::kClockOutdoor;
        INKSLIP_SNPRINTF_P(outdoor, sizeof(outdoor), INKSLIP_PSTR("%s %s%s %s"),
                           tr(lang, label), temp, uikit::kUnitCelsius, condition);
    } else {
        INKSLIP_SNPRINTF_P(outdoor, sizeof(outdoor), INKSLIP_PSTR("%s"),
                           tr(lang, StrId::kClockToWeatherHint));
    }

    const bool hasSensor = (state.boardCaps & core::kCapTempHumi) != 0;
    if (!hasSensor) {
        std::snprintf(out, cap, "%s", outdoor);
        return;
    }

    char indoor[48]{};
    if (state.indoorValid) {
        char temp[detail::kTempDigitsCapacity];
        formatTempDigits(state.indoorTempC, temp, sizeof(temp));
        INKSLIP_SNPRINTF_P(indoor, sizeof(indoor), INKSLIP_PSTR("%s %s%s %u%%"),
                           tr(lang, StrId::kClockIndoor), temp, uikit::kUnitCelsius,
                           detail::roundedHumidityPct(state.indoorHumiPct));
    } else {
        INKSLIP_SNPRINTF_P(indoor, sizeof(indoor), INKSLIP_PSTR("%s --"),
                           tr(lang, StrId::kClockIndoor));
    }
    INKSLIP_SNPRINTF_P(out, cap, INKSLIP_PSTR("%s  %s"), outdoor, indoor);
}

}  // namespace

void ClockScreen::refreshCalendar() {
    const auto lang = activeLang(config_);
    lunar_[0] = '\0';
    lastDay_ = 0;
    if (!state_->timeValid) {
        std::snprintf(headerTitle_, sizeof(headerTitle_), "%s", tr(lang, StrId::kClockTitle));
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
    lastIndoorValid_ = ctx.state.indoorValid;
    lastIndoorTempTenths_ = ctx.state.indoorValid
                                ? static_cast<int16_t>(ctx.state.indoorTempC >= 0.0f
                                                           ? ctx.state.indoorTempC * 10.0f + 0.5f
                                                           : ctx.state.indoorTempC * 10.0f - 0.5f)
                                : static_cast<int16_t>(-32768);
    lastIndoorHumiPct_ = ctx.state.indoorValid
                             ? static_cast<uint8_t>(detail::roundedHumidityPct(ctx.state.indoorHumiPct))
                             : 255u;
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

        const bool minimal = ctx.config.clockMinimalEnabled;
        const auto layout = clockLayout(ctx.compositor.viewport(), minimal);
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
                ctx.compositor.invalidate(layout.face);
            }
        }
        if (!minimal && indoorChanged && (state.boardCaps & core::kCapTempHumi)) {
            const int16_t curT = state.indoorValid
                                     ? static_cast<int16_t>(state.indoorTempC >= 0.0f
                                                                ? state.indoorTempC * 10.0f + 0.5f
                                                                : state.indoorTempC * 10.0f - 0.5f)
                                     : static_cast<int16_t>(-32768);
            const uint8_t curH = state.indoorValid
                                     ? static_cast<uint8_t>(detail::roundedHumidityPct(state.indoorHumiPct))
                                     : 255u;
            if (state.indoorValid != lastIndoorValid_ || curT != lastIndoorTempTenths_ ||
                curH != lastIndoorHumiPct_) {
                ctx.compositor.invalidate(layout.line2);
            }
            lastIndoorValid_ = state.indoorValid;
            lastIndoorTempTenths_ = curT;
            lastIndoorHumiPct_ = curH;
        }
        if (!minimal && weatherChanged) {
            ctx.compositor.invalidate(layout.line2);
        }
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
    const bool minimal = config_->clockMinimalEnabled;
    const auto layout = clockLayout(viewport, minimal);
    const bool paintFace = layout.face.intersects(damage);
    const bool paintLine1 = layout.line1.intersects(damage);
    const bool paintLine2 = !layout.line2.empty() && layout.line2.intersects(damage);
    if (!paintFace && !paintLine1 && !paintLine2) return;

    const uint8_t prevPx = font.pixelSize();
    font.setTargetPixelSize(layout.large ? 16 : 12);

    if (paintFace) {
        char time[9] = "--:--";
        if (state_->timeValid) {
            services::formatTime(*config_, state_->utcSeconds, time);
            time[5] = '\0';  // 12-hour AM/PM suffix lives in SystemBar.
        }
        const auto size = clockSize(layout, time);
        const int16_t width = static_cast<int16_t>(gfx::measureDisplayNumerals(time, size));
        const int16_t height = gfx::displayNumeralsHeight(size);
        const int16_t tx = static_cast<int16_t>(layout.face.x + (layout.face.w - width) / 2);
        const int16_t ty = static_cast<int16_t>(layout.face.y + (layout.face.h - height) / 2);
        gfx::drawDisplayNumerals(canvas, tx, ty, time, size);
    }

    if (paintLine1) {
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
        drawCenteredLine(canvas, font, layout.line1, calendar);
    }

    if (paintLine2) {
        char env[96]{};
        formatEnvLine(env, sizeof(env), *state_, lang);
        drawCenteredLine(canvas, font, layout.line2, env);
    }

    font.setTargetPixelSize(prevPx);
}

}  // namespace apps
