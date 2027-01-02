#include "apps_registry.h"
#include "bmp_wallpaper.h"
#include "fhs_paths.h"
#include "files_screen.h"
#include "i18n_generated.h"
#include "icons.h"
#include "launcher_screen.h"
#include "memo_slip.h"
#include "reader_screen.h"
#include "rss_screen.h"
#include "record_store.h"
#include "system_bar.h"
#include "utility_screens.h"
#include "widgets.h"

#include <cstdio>
#include <cstring>

namespace apps {

namespace {
LauncherScreen gLauncher;
ReaderScreen gReader;
FilesScreen gFiles;
RssScreen gRss;
ClockScreen gClock;
WeatherScreen gWeather;
TransferScreen gTransfer;
SettingsScreen gSettings;
}  // namespace

void registerAllApps(runtime::AppRuntime& rt) {
    // Construct one descriptor at a time. Eight constant aggregates would also
    // occupy DRAM on ESP8266, in addition to the registry's own copies.
    auto add = [&rt](core::AppId id, const char* title, const uint8_t* icon,
                     core::BoardCaps caps, bool visible, runtime::IScreen* screen) {
        rt.registerApp({id, title, icon, caps, visible, screen});
    };
    add(core::AppId::kLauncher, "Home", nullptr, core::kCapNone, false, &gLauncher);
    add(core::AppId::kFiles, "Files", gfx::icons::kFolder24, core::kCapNone, true, &gFiles);
    add(core::AppId::kRss, "RSS", nullptr, core::kCapNone, false, &gRss);
    add(core::AppId::kReader, "Reader", gfx::icons::kBookOpen24, core::kCapNone, false, &gReader);
    add(core::AppId::kClock, "Clock", gfx::icons::kClock24, core::kCapNone, true, &gClock);
    add(core::AppId::kWeather, "Weather", gfx::icons::kWeather24, core::kCapNone, true, &gWeather);
    add(core::AppId::kTransfer, "Transfer", gfx::icons::kTransfer24, core::kCapWifi, true, &gTransfer);
    add(core::AppId::kSettings, "Settings", gfx::icons::kSettings24, core::kCapNone, true, &gSettings);
}

namespace {
void drawStandbyHeader(gfx::Canvas& canvas, const gfx::FontRenderer& font, core::Rect vp,
                       const char* title, const runtime::AppState& state, uint8_t display) {
    const auto battery = compositor::BatteryIndicator::from(state.batteryValid, state.batteryPct,
                                                            state.batteryVolts, display);
    uikit::drawHeaderBar(canvas, font, vp, title, nullptr, &battery);
}

void drawStandbyFooter(gfx::Canvas& canvas, const gfx::FontRenderer& font, core::Rect vp,
                       int16_t bottomRuleY, int16_t bottomFooterH, const char* wakeHint) {
    const int16_t marginX = compositor::SystemBar::marginXFor(vp);
    canvas.drawDottedHLine(marginX, bottomRuleY, static_cast<int16_t>(vp.w - marginX * 2), 2, true);
    const int16_t footIconY = static_cast<int16_t>(bottomRuleY + (bottomFooterH - 16) / 2);
    canvas.drawBitmap1BppProgmem(marginX, footIconY, gfx::icons::kMoon16, 16, 16, true);
    font.drawTextEllipsis(canvas, static_cast<int16_t>(marginX + 20),
                          static_cast<int16_t>(bottomRuleY + (bottomFooterH - 12) / 2),
                          static_cast<uint16_t>(vp.w - marginX * 2 - 20), wakeHint, true);
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
bool renderMemoSlipStandby(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                           const services::Config& cfg, const runtime::AppState& state,
                           vfs::MountTable& vfs, core::Rect vp) {
    services::MemoSlipStore::Record rec{};
    {
        vfs::VfsRecordStore store(vfs, vfs::kMemoSlipStatePath);
        if (!services::MemoSlipStore::loadRecord(store, rec)) return false;
    }
    const auto& slip = rec.slip;
    if (!slip.hasData()) return false;

    const auto lang = services::i18n::langFromConfig(cfg.locale);
    const char* title = slip.title[0] ? slip.title
                                      : services::i18n::tr(lang, services::i18n::StrId::kStandbyMemoDefaultTitle);

    canvas.clear(true);
    drawStandbyHeader(canvas, font, vp, title, state, cfg.batteryDisplay);

    const bool portrait = (vp.h > vp.w);
    const int16_t marginX = compositor::SystemBar::marginXFor(vp);
    const int16_t top = static_cast<int16_t>(compositor::SystemBar::heightFor(vp) + 6);
    const int16_t bottomFooterH = vp.h >= 200 ? 34 : 26;
    const int16_t bottomRuleY = static_cast<int16_t>(vp.h - bottomFooterH);
    const int16_t contentH = static_cast<int16_t>(bottomRuleY - top - 4);
    const int16_t innerW = static_cast<int16_t>(vp.w - marginX * 2);
    const bool hasQr = slip.qrPayload[0] != '\0';

    core::Rect textArea{marginX, top, innerW, contentH};
    core::Rect qrArea{};
    if (hasQr) {
        if (portrait) {
            const int16_t maxQrH = static_cast<int16_t>(contentH * 3 / 5);
            const int16_t qrH = innerW < maxQrH ? innerW : maxQrH;
            const int16_t qrY = static_cast<int16_t>(top + contentH - qrH);
            const int16_t divY = static_cast<int16_t>(qrY - marginX);
            textArea.h = static_cast<int16_t>(divY - top - marginX);
            qrArea = {marginX, qrY, innerW, qrH};
            canvas.drawHLine(marginX, divY, innerW, true);
        } else {
            const int16_t qrW = contentH < vp.w / 3 ? contentH : static_cast<int16_t>(vp.w / 3);
            const int16_t divX = static_cast<int16_t>(vp.w - marginX - qrW - marginX);
            textArea.w = static_cast<int16_t>(divX - marginX * 2);
            qrArea = {static_cast<int16_t>(divX + marginX), top, qrW, contentH};
            canvas.drawVLine(divX, top, contentH, true);
        }
    }

    if (!hasQr && font.measureText(slip.body) <= textArea.w && !std::strchr(slip.body, '\n')) {
        font.drawTextCentered(canvas, textArea.x, static_cast<int16_t>(top + (contentH - 12) / 2),
                              static_cast<uint16_t>(textArea.w), slip.body, true);
    } else {
        if (textArea.w < 16) textArea.w = 16;
        if (textArea.h > 0) {
            uikit::drawTextBlock(canvas, font, textArea, slip.body, true, vp.h >= 200 ? 12u : 4u);
        }
    }
    if (hasQr) {
        uikit::drawQrCard(canvas, font, qrArea, slip.qrPayload, nullptr, cfg.invertDisplayEnabled);
    }
    drawStandbyFooter(canvas, font, vp, bottomRuleY, bottomFooterH,
                      services::i18n::tr(lang, services::i18n::StrId::kStandbyWakeHint));
    return true;
}
}  // namespace

void renderStandbyScreen(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                         const services::Config& cfg, const runtime::AppState& state,
                         vfs::MountTable& vfs, core::SleepReason reason) {
    const core::Rect vp = canvas.bounds();
    const uint8_t prevPx = font.pixelSize();
    font.setTargetPixelSize(12);
    const auto lang = services::i18n::langFromConfig(cfg.locale);
    using services::i18n::StrId;
    using services::i18n::tr;

    const bool portrait = (vp.h > vp.w);
    const int16_t marginX = compositor::SystemBar::marginXFor(vp);
    const int16_t headerH = compositor::SystemBar::heightFor(vp);
    const int16_t bottomFooterH = vp.h >= 200 ? 34 : 26;
    const int16_t bottomRuleY = static_cast<int16_t>(vp.h - bottomFooterH);

    if (reason == core::SleepReason::kLowBattery) {
        canvas.clear(true);
        drawStandbyHeader(canvas, font, vp, tr(lang, StrId::kStandbyLowBatTitle), state, cfg.batteryDisplay);
        const char* msg = tr(lang, StrId::kStandbyLowBatMsg);
        const int16_t bandMid = static_cast<int16_t>(headerH + (bottomRuleY - headerH) / 2);
        if (portrait) {
            const int16_t ruleW = static_cast<int16_t>(vp.w - 4 * marginX);
            const int16_t msgW = static_cast<int16_t>(vp.w - 2 * marginX);
            const int16_t msgY = static_cast<int16_t>(bandMid + 10);
            canvas.drawBitmap1BppProgmem(static_cast<int16_t>((vp.w - 24) / 2),
                                         static_cast<int16_t>(bandMid - 34),
                                         gfx::icons::kBatteryLow24, 24, 24, true);
            if (ruleW > 0) {
                canvas.drawHLine(static_cast<int16_t>(2 * marginX), bandMid, ruleW, true);
            }
            if (msgW > 12 && font.measureText(msg) <= msgW && !std::strchr(msg, '\n')) {
                font.drawTextCentered(canvas, marginX, msgY, static_cast<uint16_t>(msgW), msg, true);
            } else if (msgW > 12) {
                uikit::drawTextBlock(canvas, font,
                                     {marginX, msgY, msgW, static_cast<int16_t>(bottomRuleY - msgY - 4)},
                                     msg, true, 6u);
            }
        } else {
            const int16_t split = vp.w / 3;
            canvas.drawBitmap1BppProgmem(split / 2 - 12, bandMid - 12, gfx::icons::kBatteryLow24, 24, 24, true);
            canvas.drawVLine(split, headerH + 8, bottomRuleY - headerH - 16, true);
            font.drawTextEllipsis(canvas, split + marginX, bandMid - 6, vp.w - split - 2 * marginX,
                                  msg, true);
        }
        drawStandbyFooter(canvas, font, vp, bottomRuleY, bottomFooterH,
                          tr(lang, StrId::kStandbyWakeHint));
        font.setTargetPixelSize(prevPx);
        return;
    }

    const auto mode = static_cast<services::StandbyMode>(cfg.standbyMode);
    if (mode == services::StandbyMode::kFreezePage) {
        font.setTargetPixelSize(prevPx);
        return;  // Keep existing framebuffer intact
    }

    if (mode == services::StandbyMode::kWallpaper) {
        const core::VfsStat st = vfs.stat(vfs::kWallpaperStatePath);
        if (st.exists && !st.isDir && st.size == canvas.bufferBytes()) {
            if (vfs.readAt(vfs::kWallpaperStatePath, 0u, canvas.data(), canvas.bufferBytes()) ==
                canvas.bufferBytes()) {
                font.setTargetPixelSize(prevPx);
                return;
            }
        }
        // Keep the A7-compatible internal BMP fallback separate from the raw
        // 1-bit API file. A failed or truncated BMP never replaces the saved
        // raw wallpaper and falls through to the normal ProgressCard.
        const char* const candidates[] = {
            vfs::kLegacyWallpaperBmpPath,
            vfs::kLegacyBooksWallpaperBmpPath,
        };
        for (const char* path : candidates) {
            vfs::VfsReadStream bmp;
            if (!bmp.open(vfs, path)) continue;
            if (gfx::renderBmpWallpaper(canvas, bmp, canvas.bounds()).ok()) {
                font.setTargetPixelSize(prevPx);
                return;
            }
        }
    }

    if (mode == services::StandbyMode::kMemoSlip &&
        renderMemoSlipStandby(canvas, font, cfg, state, vfs, vp)) {
        font.setTargetPixelSize(prevPx);
        return;
    }

    // Default: Divider-based desktop-bookmark ProgressCard standby screen (ADR-0022).
    canvas.clear(true);
    drawStandbyHeader(canvas, font, vp, tr(lang, StrId::kStandbyHeader), state, cfg.batteryDisplay);

    const bool large = (vp.h >= 200) && (vp.w >= 200);
    const uint8_t titlePx = large ? uikit::uiFontPxFor(vp, font, 16u) : 12u;
    const int16_t contentX = 2 * marginX;
    const int16_t rightEdge = static_cast<int16_t>(vp.w - contentX);
    const int16_t contentW = static_cast<int16_t>(rightEdge - contentX);
    const int16_t bodyH = static_cast<int16_t>(bottomRuleY - headerH);
    const bool showRun = (state.readingRunSeconds >= 60u || state.readingRunPages > 0u);
    const int16_t blockH = large ? static_cast<int16_t>(64 + (titlePx - 12)) : (showRun ? 46 : 34);
    const int16_t bodyTop = static_cast<int16_t>(headerH + (bodyH - blockH) / 2);

    const bool hasBook = (cfg.lastBookPath[0] != '\0');
    const char* bookName = hasBook ? vfs::baseName(cfg.lastBookPath)
                                   : tr(lang, StrId::kStandbyNoRecentBook);
    font.setTargetPixelSize(titlePx);
    font.drawTextCentered(canvas, contentX, bodyTop,
                          static_cast<uint16_t>(contentW > 12 ? contentW : 12), bookName, true);
    font.setTargetPixelSize(12);

    if (hasBook && (!vfs::parseSdPartitionPath(cfg.lastBookPath) || state.sdMounted)) {
        uint8_t pct = 0u;
        const core::VfsStat st = vfs.stat(cfg.lastBookPath);
        if (st.exists && !st.isDir && st.size > 0u) {
            const uint32_t off = cfg.lastBookOffset > st.size ? st.size : cfg.lastBookOffset;
            pct = static_cast<uint8_t>((static_cast<uint64_t>(off) * 100u) / st.size);
        }
        char pctBuf[8];
        INKSLIP_SNPRINTF_P(pctBuf, sizeof(pctBuf), INKSLIP_PSTR("%u%%"), static_cast<unsigned>(pct));
        const uint16_t pw = font.measureText(pctBuf);
        const int16_t barY = static_cast<int16_t>(bodyTop + (large ? 28 + (titlePx - 12) : 20));
        const int16_t px = static_cast<int16_t>(rightEdge - static_cast<int16_t>(pw));
        font.drawText(canvas, px, static_cast<int16_t>(barY - 2), pctBuf, true);
        const int16_t barW = static_cast<int16_t>(px - contentX - 8);
        if (barW > 18) {
            uikit::drawProgressBar(canvas, {contentX, barY, barW, 8}, pct, 100u, true);
        }
    }

    if (state.readingRunSeconds >= 60u || state.readingRunPages > 0u) {
        char dur[24]{};
        const uint32_t totalMin = state.readingRunSeconds / 60u;
        if (totalMin < 60u) {
            std::snprintf(dur, sizeof(dur), services::i18n::durationMinutesFmt(lang),
                          static_cast<unsigned>(totalMin));
        } else {
            std::snprintf(dur, sizeof(dur), services::i18n::durationHoursMinutesFmt(lang),
                          static_cast<unsigned>(totalMin / 60u),
                          static_cast<unsigned>(totalMin % 60u));
        }
        char runLine[64]{};
        INKSLIP_SNPRINTF_P(runLine, sizeof(runLine), INKSLIP_PSTR("%s %s  P:%lu"),
                           tr(lang, StrId::kReaderReadingTimeLabel), dur,
                           static_cast<unsigned long>(state.readingRunPages));
        font.drawTextCentered(canvas, contentX,
                              static_cast<int16_t>(bodyTop + (large ? 52 + (titlePx - 12) : 34)),
                              static_cast<uint16_t>(contentW > 12 ? contentW : 12), runLine, true);
    }

    drawStandbyFooter(canvas, font, vp, bottomRuleY, bottomFooterH,
                      tr(lang, StrId::kStandbyWakeHint));
    font.setTargetPixelSize(prevPx);
}

}  // namespace apps
