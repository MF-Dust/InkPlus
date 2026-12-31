#include "utility_screens.h"
#include "utility_screens_internal.h"

#include <cstdio>

#include "display_numerals.h"
#include "display_time.h"
#include "lunar_calendar.h"
#include "progmem.h"
#include "system_bar.h"
#include "utf8.h"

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

// Rendering and damage tracking share the exact same boundaries.
struct ClockLayout {
    core::Rect face;
    core::Rect footer;
    int16_t side;
    bool large;
};

ClockLayout clockLayout(core::Rect viewport, bool minimal) {
    const int16_t top = compositor::SystemBar::heightFor(viewport);
    const int16_t margin = compositor::SystemBar::marginXFor(viewport);
    const int16_t footer = viewport.h >= 200 ? 32 : 18;
    const int16_t width = static_cast<int16_t>(viewport.w - 2 * margin);
    const core::Rect face{static_cast<int16_t>(viewport.x + margin), static_cast<int16_t>(viewport.y + top),
                          width, static_cast<int16_t>(viewport.h - top - footer)};
    const bool large = face.h >= 200 && width >= 340;
    // Reserve space for two digits and a clear gap to both vertical rules.
    const int16_t side = static_cast<int16_t>((width - (large ? 168 : 104)) / 2);
    return {face, {face.x, face.bottom(), width, footer},
            static_cast<int16_t>(minimal || side < 72 ? 0 : side), large};
}

DisplayNumeralSize clockSize(const ClockLayout& layout, const char* time) {
    if (layout.side) return layout.large ? DisplayNumeralSize::kLarge200 : DisplayNumeralSize::kLarge;
    const auto size = layout.large ? DisplayNumeralSize::kLarge200 : DisplayNumeralSize::kLarge150;
    if (gfx::measureDisplayNumerals(time, size) <= layout.face.w) return size;
    return gfx::measureDisplayNumerals(time, DisplayNumeralSize::kLarge) <= layout.face.w
               ? DisplayNumeralSize::kLarge : DisplayNumeralSize::kMedium;
}

core::Rect minuteBounds(const ClockLayout& layout, bool oneDigit) {
    // Display numerals have equal digit advances. Use the renderer's scaling and
    // centering (including 1.5x rounding) for the rightmost one or two cells.
    const auto& face = layout.face;
    const auto size = clockSize(layout, "00:00");
    const int16_t height = gfx::displayNumeralsHeight(size);
    const int16_t width = gfx::measureDisplayNumerals(layout.side ? "00" : "00:00", size);
    const int16_t changed = gfx::measureDisplayNumerals(oneDigit ? "0" : "00", size);
    const int16_t x = static_cast<int16_t>(face.x + (face.w - width) / 2 + width - changed);
    const int16_t gap = layout.large ? 12 : 2;
    const int16_t y = static_cast<int16_t>(face.y + (layout.side
        ? (face.h - 2 * height - gap) / 2 + height + gap : (face.h - height) / 2));
    return {x, y, changed, height};
}

void drawTime(gfx::Canvas& canvas, core::Rect face, const char* digits, int16_t y, DisplayNumeralSize size) {
    const int16_t width = static_cast<int16_t>(gfx::measureDisplayNumerals(digits, size));
    gfx::drawDisplayNumerals(canvas, static_cast<int16_t>(face.x + (face.w - width) / 2), y, digits, size);
}

void drawSide(gfx::Canvas& canvas, const gfx::FontRenderer& font, core::Rect side,
              const char* date, const uint8_t* icon, const char* number, const char* unit) {
    const bool large = font.pixelSize() > 12;
    const int16_t cx = static_cast<int16_t>(side.x + side.w / 2);
    int16_t dateY = static_cast<int16_t>(side.y + (side.h - font.pixelSize()) / 2);
    if (number) {
        const int16_t rule = static_cast<int16_t>(side.y + side.h * 2 / 3);
        constexpr auto size = DisplayNumeralSize::kMedium;
        const int16_t height = gfx::displayNumeralsHeight(size);
        const int16_t gap = large ? 14 : 5;
        const int16_t iconY = static_cast<int16_t>(side.y + (rule - side.y - 16 - gap - height) / 2);
        canvas.drawBitmap1BppProgmem(cx - 8, iconY, icon, 16, 16);
        const int16_t y = static_cast<int16_t>(iconY + 16 + gap);
        const int16_t digits = static_cast<int16_t>(gfx::measureDisplayNumerals(number, size));
        const int16_t width = static_cast<int16_t>(digits + (unit[0] ? 2 + font.measureText(unit) : 0));
        if (width <= side.w - 4) {
            const int16_t x = static_cast<int16_t>(cx - width / 2);
            gfx::drawDisplayNumerals(canvas, x, y, number, size);
            font.drawText(canvas, x + digits + 2, y + height - font.pixelSize(), unit, true);
        } else {
            // A signed or three-digit temperature must keep its unit inside the column.
            char compact[detail::kTempDigitsCapacity + sizeof(uikit::kUnitCelsius)];
            INKSLIP_SNPRINTF_P(compact, sizeof(compact), INKSLIP_PSTR("%s%s"), number, unit);
            font.drawTextCentered(canvas, side.x, y, side.w, compact, true);
        }
        canvas.drawDottedHLine(side.x + 6, rule, side.w - 12, 2, true);
        dateY = static_cast<int16_t>(rule + (side.bottom() - rule - font.pixelSize()) / 2);
    }
    font.drawTextCentered(canvas, side.x, dateY, side.w, date, true);
}

bool staleWeather(const runtime::AppState& state) {
    return state.timeValid && state.weather.isStale(state.utcSeconds);
}

void drawFooter(gfx::Canvas& canvas, const gfx::FontRenderer& font, core::Rect area,
                const runtime::AppState& state, services::i18n::Lang lang,
                const char* lunar, const char* date, const char* weekday, bool minimal,
                bool compactIndoor) {
    canvas.drawHLine(area.x, area.y, area.w, true);
    char text[96];
    if (minimal) {
        if (compactIndoor && (state.boardCaps & core::kCapTempHumi) && state.indoorValid) {
            char temp[detail::kTempDigitsCapacity];
            formatTempDigits(state.indoorTempC, temp, sizeof(temp));
            INKSLIP_SNPRINTF_P(text, sizeof(text), INKSLIP_PSTR("%s  %s  %s%s %u%%"),
                               date, weekday, temp, uikit::kUnitCelsius,
                               detail::roundedHumidityPct(state.indoorHumiPct));
        } else {
            INKSLIP_SNPRINTF_P(text, sizeof(text), INKSLIP_PSTR("%s  %s%s%s"),
                               date, weekday, lunar[0] ? "  " : "", lunar);
        }
    } else {
        const auto& weather = state.weather;
        const char* gap = lunar[0] ? "  " : "";
        if (weather.hasData()) {
            char temp[detail::kTempDigitsCapacity];
            services::WeatherStore::formatTenths(weather.tempTenths, temp, sizeof(temp));
            const char* condition = weather.condCode
                                        ? services::i18n::weatherConditionName(lang, weather.condCode)
                                        : weather.condition;
            const auto label = staleWeather(state) ? StrId::kWeatherStaleTag : StrId::kClockOutdoor;
            INKSLIP_SNPRINTF_P(text, sizeof(text), INKSLIP_PSTR("%s%s%s  %s%s  %s"),
                               lunar, gap, tr(lang, label), temp, uikit::kUnitCelsius, condition);
        } else {
            INKSLIP_SNPRINTF_P(text, sizeof(text), INKSLIP_PSTR("%s%s%s"),
                               lunar, gap, tr(lang, StrId::kClockToWeatherHint));
        }
    }
    font.drawTextCentered(canvas, area.x, area.y + (area.h - font.pixelSize()) / 2, area.w, text, true);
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

        const auto layout = clockLayout(ctx.compositor.viewport(), ctx.config.clockMinimalEnabled);
        const auto& face = layout.face;
        if (timeChanged) {
            const bool clean = minute < lastCleanMinute_ ||
                               (minute - lastCleanMinute_) >= ctx.config.clockFullCleanMinutes;
            // Longer jumps already require a clean refresh. Day 0 denotes an unset clock.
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
                const int16_t side = layout.side;
                ctx.compositor.invalidate({static_cast<int16_t>(face.x + side), face.y,
                                           static_cast<int16_t>(face.w - side * 2), face.h});
            }
        }
        if (layout.side && indoorChanged && (state.boardCaps & core::kCapTempHumi)) {
            const int16_t curT = state.indoorValid
                                     ? static_cast<int16_t>(state.indoorTempC >= 0.0f
                                                                ? state.indoorTempC * 10.0f + 0.5f
                                                                : state.indoorTempC * 10.0f - 0.5f)
                                     : static_cast<int16_t>(-32768);
            const uint8_t curH = state.indoorValid
                                     ? static_cast<uint8_t>(detail::roundedHumidityPct(state.indoorHumiPct))
                                     : 255u;
            const bool tempChanged = (state.indoorValid != lastIndoorValid_) || (curT != lastIndoorTempTenths_);
            const bool humiChanged = (state.indoorValid != lastIndoorValid_) || (curH != lastIndoorHumiPct_);
            const int16_t sideH = static_cast<int16_t>(face.h * 2 / 3);
            if (tempChanged) {
                ctx.compositor.invalidate({face.x, face.y, layout.side, sideH});
            }
            if (humiChanged) {
                ctx.compositor.invalidate({static_cast<int16_t>(face.right() - layout.side), face.y,
                                           layout.side, sideH});
            }
            lastIndoorValid_ = state.indoorValid;
            lastIndoorTempTenths_ = curT;
            lastIndoorHumiPct_ = curH;
        }
        if (layout.side && weatherChanged) ctx.compositor.invalidate(layout.footer);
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
    const auto layout = clockLayout(viewport, config_->clockMinimalEnabled);
    const auto& face = layout.face;
    const bool paintFace = face.intersects(damage);
    const bool paintFooter = layout.footer.intersects(damage);
    if (!paintFace && !paintFooter) return;
    const bool large = layout.large;
    const bool minimal = layout.side == 0;
    const uint8_t prevPx = font.pixelSize();
    font.setTargetPixelSize(large ? 16 : 12);

    char time[9] = "--:--";
    char date[16] = "--";
    const char* weekday = "--";
    if (state_->timeValid) {
        services::formatTime(*config_, state_->utcSeconds, time);
        time[5] = '\0';  // The 12-hour suffix is in SystemBar.
        const auto dt = services::localTime(*config_, state_->utcSeconds);
        INKSLIP_SNPRINTF_P(date, sizeof(date), INKSLIP_PSTR("%04u-%02u-%02u"),
                           static_cast<unsigned>(dt.year), static_cast<unsigned>(dt.month),
                           static_cast<unsigned>(dt.day));
        weekday = services::i18n::weekdayName(lang, dt.weekday());
    }

    if (paintFace && minimal) {
        const auto size = clockSize(layout, time);
        drawTime(canvas, face, time, face.y + (face.h - gfx::displayNumeralsHeight(size)) / 2, size);
    } else if (paintFace) {
        const int16_t side = layout.side;
        const core::Rect centerRect{static_cast<int16_t>(face.x + side), face.y,
                                    static_cast<int16_t>(face.w - side * 2), face.h};
        const core::Rect leftRect{face.x, face.y, side, face.h};
        const core::Rect rightRect{static_cast<int16_t>(face.right() - side), face.y, side, face.h};
        const int16_t inset = large ? 16 : 4;
        const bool paintCenter = centerRect.intersects(damage);
        const bool paintLeft = leftRect.intersects(damage);
        const bool paintRight = rightRect.intersects(damage);
        if (paintCenter) {
            const auto size = clockSize(layout, time);
            const int16_t height = gfx::displayNumeralsHeight(size);
            const int16_t gap = large ? 12 : 2;
            const int16_t y = static_cast<int16_t>(face.y + (face.h - 2 * height - gap) / 2);
            time[2] = '\0';
            drawTime(canvas, face, time, y, size);
            drawTime(canvas, face, time + 3, y + height + gap, size);
            if (large) {
                const int16_t cx = static_cast<int16_t>(face.x + face.w / 2);
                const int16_t dotY = static_cast<int16_t>(y + height + gap / 2 - 1);
                canvas.fillRect(static_cast<int16_t>(cx - 5), dotY, 2, 2, true);
                canvas.fillRect(static_cast<int16_t>(cx + 3), dotY, 2, 2, true);
            }
            canvas.drawVLine(face.x + side, face.y + inset, face.h - 2 * inset, true);
            canvas.drawVLine(face.right() - side - 1, face.y + inset, face.h - 2 * inset, true);
        }
        if (paintLeft || paintRight) {
            const bool sensor = (state_->boardCaps & core::kCapTempHumi) != 0;
            const bool valid = sensor && state_->indoorValid;
            if (paintLeft) {
                char temp[detail::kTempDigitsCapacity] = "--";
                if (valid) formatTempDigits(state_->indoorTempC, temp, sizeof(temp));
                drawSide(canvas, font, leftRect, weekday,
                         gfx::icons::kThermometer16, sensor ? temp : nullptr, valid ? uikit::kUnitCelsius : "");
            }
            if (paintRight) {
                char humidity[sizeof("100")] = "--";
                if (valid) {
                    INKSLIP_SNPRINTF_P(humidity, sizeof(humidity), INKSLIP_PSTR("%u"),
                                       detail::roundedHumidityPct(state_->indoorHumiPct));
                }
                drawSide(canvas, font, rightRect, date,
                         gfx::icons::kDroplet16, sensor ? humidity : nullptr, valid ? "%" : "");
            }
        }
    }
    if (paintFooter) {
        drawFooter(canvas, font, layout.footer, *state_, lang, lunar_, date, weekday, minimal,
                   minimal && !config_->clockMinimalEnabled);
    }
    font.setTargetPixelSize(prevPx);
}

}  // namespace apps
