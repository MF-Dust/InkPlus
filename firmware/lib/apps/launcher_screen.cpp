#include "launcher_screen.h"
#include "progmem.h"
#include "book_repository.h"
#include "fhs_paths.h"
#include "i18n_generated.h"
#include "icons.h"
#include "system_bar.h"

#include <cstdio>

namespace apps {

namespace {
const char* localizedAppTitle(core::AppId id, const char* fallback, services::i18n::Lang lang) {
    using services::i18n::StrId;
    switch (id) {
        case core::AppId::kFiles: return services::i18n::tr(lang, StrId::kLauncherFiles);
        case core::AppId::kReader: return services::i18n::tr(lang, StrId::kLauncherReader);
        case core::AppId::kClock: return services::i18n::tr(lang, StrId::kLauncherClock);
        case core::AppId::kWeather: return services::i18n::tr(lang, StrId::kLauncherWeather);
        case core::AppId::kTransfer: return services::i18n::tr(lang, StrId::kLauncherTransfer);
        case core::AppId::kSettings: return services::i18n::tr(lang, StrId::kLauncherSettings);
        default: return fallback ? fallback : "";
    }
}
}  // namespace

// Keep the permanent screen in .bss instead of storing its buffers in the image.
LauncherScreen::LauncherScreen() = default;

void LauncherScreen::refreshLastBook(runtime::ScreenContext& ctx) {
    lastRunSeconds_ = ctx.state.readingRunSeconds;
    lastRunPages_ = ctx.state.readingRunPages;
    hasLastBook_ = (ctx.config.lastBookPath[0] != '\0');
    lastBookPct_ = 0u;
    progressKnown_ = false;
    if (!hasLastBook_) return;

    // The saved title is enough to offer Continue Reading before first use.
    if (ctx.sdStorage && vfs::parseSdPartitionPath(ctx.config.lastBookPath)) {
        const auto state = ctx.sdStorage->tableState();
        if (state != core::SdTableState::kReady) {
            hasLastBook_ = state == core::SdTableState::kUnprobed;
            return;
        }
    }
    const core::VfsStat st = ctx.vfs.stat(ctx.config.lastBookPath);
    if (!st.exists || st.isDir) {
        hasLastBook_ = false;
        return;
    }
    progressKnown_ = true;
    if (st.size > 0u) {
        // Config is not rewritten on every turn. Resolve the actual saved
        // position only after the SD readiness check above.
        const uint32_t off = reader::BookRepository(ctx.vfs).resumeOffset(ctx.config.lastBookPath);
        ctx.config.lastBookOffset = off;
        lastBookPct_ = static_cast<uint8_t>((static_cast<uint64_t>(off) * 100u) / st.size);
    }
}

void LauncherScreen::onEnter(runtime::ScreenContext& ctx) {
    cfg_ = &ctx.config;
    count_ = static_cast<uint16_t>(
        ctx.registry.listLauncherModules(ctx.state.boardCaps, mods_, runtime::AppRegistry::kMaxModules));
    focusIndex_ = 0u;
    refreshLastBook(ctx);
    syncLayout(ctx.compositor.viewport());
}

void LauncherScreen::onResume(runtime::ScreenContext& ctx) {
    cfg_ = &ctx.config;
    refreshLastBook(ctx);
    syncLayout(ctx.compositor.viewport());
}

void LauncherScreen::syncLayout(core::Rect viewport) {
    lastViewport_ = viewport;
    const bool large = (viewport.h >= 200);
    const int16_t marginX = compositor::SystemBar::marginXFor(viewport);
    const int16_t top = static_cast<int16_t>(viewport.y + compositor::SystemBar::heightFor(viewport) + (large ? 14 : 6));
    const int16_t resumeH = large ? 56 : 35;
    const int16_t bottomMargin = large ? 14 : 6;
    const int16_t gapY = large ? 14 : 6;

    resumeRect_ = {
        static_cast<int16_t>(viewport.x + marginX),
        static_cast<int16_t>(viewport.bottom() - bottomMargin - resumeH),
        static_cast<int16_t>(viewport.w - marginX * 2),
        resumeH,
    };

    const int16_t gridH = static_cast<int16_t>(resumeRect_.y - gapY - top);
    const core::Rect gridArea{resumeRect_.x, top, resumeRect_.w,
                              static_cast<int16_t>(gridH > 40 ? gridH : 40)};
    grid_.configure(gridArea, count_, large ? 64 : 50, gridArea.h);
}

core::Rect LauncherScreen::focusRect(uint16_t index) const {
    if (index < count_) return uikit::tileUnderline(grid_.tileRect(index));
    return {resumeRect_.x, resumeRect_.y, 4, resumeRect_.h};
}

void LauncherScreen::onEvent(const core::Event& ev, runtime::ScreenContext& ctx) {
    cfg_ = &ctx.config;
    if (ev.type != core::EventType::kAction) return;
    const uint16_t total = static_cast<uint16_t>(count_ + 1u);  // Apps + bottom Continue Reading bar
    switch (ev.data.action) {
        case core::Action::kPrev: {
            const uint16_t oldIdx = focusIndex_;
            focusIndex_ = static_cast<uint16_t>((focusIndex_ + total - 1u) % total);
            if (focusIndex_ != oldIdx) {
                ctx.compositor.invalidate(focusRect(oldIdx).unite(focusRect(focusIndex_)));
            }
            break;
        }
        case core::Action::kNext: {
            const uint16_t oldIdx = focusIndex_;
            focusIndex_ = static_cast<uint16_t>((focusIndex_ + 1u) % total);
            if (focusIndex_ != oldIdx) {
                ctx.compositor.invalidate(focusRect(oldIdx).unite(focusRect(focusIndex_)));
            }
            break;
        }
        case core::Action::kConfirm: {
            if (focusIndex_ < count_ && mods_[focusIndex_]) {
                ctx.commands.push(core::Command::pushApp(mods_[focusIndex_]->id));
            } else {
                // Continue Reading bar: open Reader if a recent book exists, otherwise open Files.
                if (hasLastBook_) {
                    ctx.commands.push(core::Command::pushApp(core::AppId::kReader));
                } else {
                    ctx.commands.push(core::Command::pushApp(core::AppId::kFiles));
                }
            }
            break;
        }
        default:
            break;
    }
}

void LauncherScreen::renderResumeBar(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                                     bool selected) const {
    if (resumeRect_.empty()) return;
    const core::Rect r = resumeRect_;
    const auto lang = services::i18n::langFromConfig(cfg_ ? cfg_->locale : 0u);
    using services::i18n::StrId;
    using services::i18n::tr;

    canvas.fillRect(r, false);
    canvas.drawHLine(r.x, r.y, r.w, true);
    if (selected) canvas.fillRect(r.x + 1, r.y + 6, 3, r.h - 12, true);

    const uint8_t prevPx = font.pixelSize();
    const uint8_t px = (r.h >= 44) ? uikit::uiFontPxFor(lastViewport_, font, 14u) : 12u;
    font.setTargetPixelSize(px);

    // Compact book icon badge column to maximize horizontal space for the book title.
    const int16_t tagW = (r.h >= 44) ? 34 : 24;
    const int16_t accentOff = 5;
    const uint8_t iconSz = (r.h >= 44) ? 24u : 16u;
    const uint8_t* bookIcon = (r.h >= 44) ? gfx::icons::kBookOpen24 : gfx::icons::kBookOpen16;
    canvas.drawBitmap1BppProgmem(static_cast<int16_t>(r.x + accentOff + (tagW - iconSz) / 2),
                                 static_cast<int16_t>(r.y + (r.h - iconSz) / 2),
                                 bookIcon, iconSz, iconSz, true);
    const int16_t sepX = static_cast<int16_t>(r.x + accentOff + tagW);

    constexpr bool fgBlack = true;
    const char* bookTitle = (hasLastBook_ && cfg_)
                                ? vfs::baseName(cfg_->lastBookPath)
                                : tr(lang, StrId::kStandbyNoRecentBook);
    const int16_t titleX = static_cast<int16_t>(sepX + 8);
    const int16_t rightPad = static_cast<int16_t>(r.right() - 8);

    if (r.h >= 44) {
        // 400x300 spacious Continue Reading bar.
        if (progressKnown_) {
            const int16_t line1Y = static_cast<int16_t>(r.y + (px >= 14u ? 7 : 8));
            const int16_t line2Y = static_cast<int16_t>(r.y + 28);
            int16_t titleRight = rightPad;
            if (lastRunSeconds_ >= 60u || lastRunPages_ > 0u) {
                char runBuf[32]{};
                const uint32_t mins = lastRunSeconds_ / 60u;
                if (mins >= 60u && lastRunPages_ > 0u) {
                    INKSLIP_SNPRINTF_P(runBuf, sizeof(runBuf), INKSLIP_PSTR("%luh%02lum / P:%lu"),
                                  static_cast<unsigned long>(mins / 60u),
                                  static_cast<unsigned long>(mins % 60u),
                                  static_cast<unsigned long>(lastRunPages_));
                } else if (mins > 0u && lastRunPages_ > 0u) {
                    INKSLIP_SNPRINTF_P(runBuf, sizeof(runBuf), INKSLIP_PSTR("%lum / P:%lu"),
                                  static_cast<unsigned long>(mins),
                                  static_cast<unsigned long>(lastRunPages_));
                } else if (mins > 0u) {
                    INKSLIP_SNPRINTF_P(runBuf, sizeof(runBuf), INKSLIP_PSTR("%lum"), static_cast<unsigned long>(mins));
                } else {
                    INKSLIP_SNPRINTF_P(runBuf, sizeof(runBuf), INKSLIP_PSTR("P:%lu"), static_cast<unsigned long>(lastRunPages_));
                }
                const uint16_t rw = font.measureText(runBuf);
                const int16_t rx = static_cast<int16_t>(rightPad - static_cast<int16_t>(rw));
                if (rx > titleX + 48) {
                    font.drawText(canvas, rx, line1Y, runBuf, fgBlack);
                    titleRight = static_cast<int16_t>(rx - 8);
                }
            }
            if (titleRight > titleX + 12) {
                font.drawTextEllipsisKeepExt(canvas, titleX, line1Y,
                                      static_cast<uint16_t>(titleRight - titleX), bookTitle, fgBlack);
            }
            char pctBuf[16];
            INKSLIP_SNPRINTF_P(pctBuf, sizeof(pctBuf), INKSLIP_PSTR("%u%%"), static_cast<unsigned>(lastBookPct_));
            const uint16_t pw = font.measureText(pctBuf);
            const int16_t pxPos = static_cast<int16_t>(rightPad - static_cast<int16_t>(pw));
            font.drawText(canvas, pxPos, line2Y, pctBuf, fgBlack);
            const int16_t barW = static_cast<int16_t>(pxPos - titleX - 10);
            if (barW > 24) {
                uikit::drawProgressBar(canvas, {titleX, static_cast<int16_t>(line2Y + (px - 7) / 2), barW, 7},
                                       lastBookPct_, 100u, fgBlack);
            }
        } else {
            const int16_t cy = static_cast<int16_t>(r.y + (r.h - 16) / 2);
            canvas.drawBitmap1BppProgmem(static_cast<int16_t>(rightPad - 16), cy,
                                         gfx::icons::kChevronRight16, 16, 16, fgBlack);
            const int16_t textEnd = static_cast<int16_t>(rightPad - 20);
            if (textEnd > titleX + 12) {
                font.drawTextEllipsis(canvas, titleX, static_cast<int16_t>(r.y + (r.h - px) / 2),
                                      static_cast<uint16_t>(textEnd - titleX), bookTitle, fgBlack);
            }
        }
    } else {
        // Keep the title on one line and reserve the full width below for progress.
        const int16_t textY = static_cast<int16_t>(r.y + (r.h - 12) / 2);
        int16_t rightEdge = rightPad;
        if (progressKnown_) {
            char pctBuf[8];
            INKSLIP_SNPRINTF_P(pctBuf, sizeof(pctBuf), INKSLIP_PSTR("%u%%"), static_cast<unsigned>(lastBookPct_));
            const uint16_t pw = font.measureText(pctBuf);
            const int16_t px = static_cast<int16_t>(rightEdge - static_cast<int16_t>(pw));
            font.drawText(canvas, px, textY, pctBuf, fgBlack);
            rightEdge = static_cast<int16_t>(px - 6);

            uikit::drawProgressBar(canvas, {static_cast<int16_t>(r.x + 6),
                                           static_cast<int16_t>(r.bottom() - 5),
                                           static_cast<int16_t>(r.w - 12), 4},
                                   lastBookPct_, 100u, true);
        } else {
            const int16_t cy = static_cast<int16_t>(r.y + (r.h - 16) / 2);
            canvas.drawBitmap1BppProgmem(static_cast<int16_t>(rightEdge - 16), cy,
                                         gfx::icons::kChevronRight16, 16, 16, fgBlack);
            rightEdge = static_cast<int16_t>(rightEdge - 20);
        }
        if (rightEdge > titleX + 12) {
            font.drawTextEllipsisKeepExt(canvas, titleX, textY,
                                  static_cast<uint16_t>(rightEdge - titleX), bookTitle, fgBlack);
        }
    }

    font.setTargetPixelSize(prevPx);
}

void LauncherScreen::render(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                            core::Rect viewport, core::Rect damage) {
    if (viewport != lastViewport_) {
        syncLayout(viewport);
    }
    const auto lang = services::i18n::langFromConfig(cfg_ ? cfg_->locale : 0u);
    for (uint16_t i = 0; i < count_; ++i) {
        const core::Rect r = grid_.tileRect(i);
        if (!r.intersects(damage)) continue;
        uikit::drawModeTile(canvas, font, r, mods_[i]->icon24Pgm, 24u,
                            localizedAppTitle(mods_[i]->id, mods_[i]->title, lang),
                            i == focusIndex_);
    }
    if (resumeRect_.intersects(damage)) {
        renderResumeBar(canvas, font, focusIndex_ == count_);
    }
}

}  // namespace apps
