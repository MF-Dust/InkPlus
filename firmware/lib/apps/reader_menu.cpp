#include "reader_screen.h"
#include "display_time.h"
#include "book_repository.h"
#include "emergency_font.h"
#include "fhs_paths.h"
#include "i18n_generated.h"
#include "icons.h"
#include "system_bar.h"
#include "text_decoder.h"

#include <cstdio>
#include <cstring>

#include "reader_screen_internal.h"

namespace apps {

using namespace reader_detail;

void ReaderScreen::drawMenuSummary(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                                   core::Rect box) const {
    const auto* ws = workspace();
    if (!ws) return;
    using services::i18n::StrId;
    using services::i18n::tr;
    const auto lang = activeLang(cfgRef_);
    const bool narrow = box.w < 200;
    const int16_t margin = compositor::SystemBar::marginXFor(box);
    const int16_t x = box.x + margin;
    const int16_t y = box.y + 8;
    const int16_t right = box.right() - margin;
    const int16_t timeY = narrow ? y + 45 : y;
    const uint8_t prevPx = font.pixelSize();
    font.setTargetPixelSize(12);
    int16_t edge = battery_.draw(canvas, font, x + 36, right, timeY);
    const char* time = clockText_[0] ? clockText_ : "--:--";
    const int16_t timeX = narrow ? x : static_cast<int16_t>(edge - font.measureText(time));
    font.drawText(canvas, timeX, timeY, time, true);

    char page[32];
    formatPage(*ws, page, sizeof(page));
    const int16_t pageY = narrow ? y + 30 : y + 16;
    edge = right;
    if (ws->pageIndex.isComplete() || ws->pageIndex.nextOffset() > currentOffset_) {
        char pct[8];
        std::snprintf(pct, sizeof(pct), "%u%%", progressPercent(*ws));
        edge -= font.measureText(pct);
        font.drawText(canvas, edge, pageY, pct, true);
        edge -= 8;
    }
    const int16_t pageX = narrow ? x : static_cast<int16_t>(edge - font.measureText(page));
    font.drawTextEllipsis(canvas, pageX, pageY, edge - pageX, page, true);

    // User text may need glyphs outside the Emergency Font. Use the Reading External Font when
    // available, otherwise the active UI font chain, with Emergency Font as the final fallback.
    const gfx::IFontSource* titlePrimary =
        ws->externalFont.isOpen() ? static_cast<const gfx::IFontSource*>(&ws->externalFont)
                                  : font.primarySource();
    const gfx::IFontSource* titleFallback =
        ws->externalFont.isOpen()
            ? readerFallbackSource(font)
            : (font.fallbackSource() ? font.fallbackSource() : font.primarySource());
    const gfx::FontRenderer textFont(titlePrimary, titleFallback);
    textFont.setTargetPixelSize(12);
    const int16_t titleW = static_cast<int16_t>((narrow ? right : timeX - 8) - x);
    if (titleW > 0) {
        textFont.drawTextEllipsis(canvas, x, y, static_cast<uint16_t>(titleW), barTitle(), true);
    }
    const int16_t idx = chapterAt(ws->chapters, currentOffset_);
    const auto* chapter = idx >= 0 ? ws->chapters.entry(idx).title
                                   : tr(lang, idx == kChapterLimit ? StrId::kReaderLimit :
                                              idx == kScanning ? StrId::kReaderScanning : StrId::kReaderNoChapter);
    const int16_t chapW = static_cast<int16_t>((narrow ? right : pageX - 8) - x);
    if (chapW > 0) {
        textFont.drawTextEllipsis(canvas, x, y + 15, static_cast<uint16_t>(chapW), chapter, true);
    }
    font.setTargetPixelSize(prevPx);
}

core::Rect ReaderScreen::ReaderMenuOverlay::bounds(core::Rect viewport) const {
    if (viewport.empty()) return {};
    const int16_t dockH = viewport.h > viewport.w ? 16 + kItemCount * 22
                                                 : 13 + (viewport.h >= 200 ? 52 : 42);
    const int16_t h = dockH + summaryHeight(viewport);
    return h < viewport.h ? core::Rect{viewport.x, static_cast<int16_t>(viewport.bottom() - h), viewport.w, h}
                          : viewport;
}

core::Rect ReaderScreen::ReaderMenuOverlay::itemRect(core::Rect viewport, core::Rect box, uint8_t index) {
    const int16_t margin = compositor::SystemBar::marginXFor(viewport);
    const int16_t left = box.x + margin;
    const int16_t width = box.w - 2 * margin;
    const int16_t divY = box.y + 3 + summaryHeight(viewport);
    if (viewport.h > viewport.w) {
        const int16_t zoneTop = divY + 3;
        const int16_t zoneH = box.bottom() - 3 - zoneTop;
        const int16_t startY = zoneTop + (zoneH - kItemCount * 22 + 2) / 2;
        return {left, static_cast<int16_t>(startY + index * 22), width, 20};
    }
    const int16_t gap = viewport.w >= 360 ? 6 : 3;
    const int32_t span = width + gap;
    const int16_t x0 = left + index * span / kItemCount;
    const int16_t x1 = left + (index + 1) * span / kItemCount - gap;
    const int16_t y = divY + 6;
    return {x0, y, static_cast<int16_t>(x1 > x0 ? x1 - x0 : 1), static_cast<int16_t>(box.bottom() - y - 6)};
}

core::Rect ReaderScreen::ReaderMenuOverlay::actionDamage(core::Rect viewport) const {
    const auto box = bounds(viewport);
    return itemRect(viewport, box, previousFocus_).unite(itemRect(viewport, box, focus_));
}

void ReaderScreen::ReaderMenuOverlay::render(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                                             core::Rect viewport, core::Rect damage) {
    const core::Rect box = bounds(viewport);
    if (box.empty()) return;

    if (!owner_) return;
    const auto lang = activeLang(owner_->cfgRef_);
    const auto* ws = owner_->workspace();
    const bool bookmarked = ws && ws->state.containsBookmark(owner_->currentOffset_);
    using services::i18n::StrId;
    using services::i18n::tr;

    // 3px white moat at top + 2px crisp black divider (ADR-0022).
    // When damage is strictly inside the dock area, skip redrawing the header & summary.
    const int16_t headerDivY = static_cast<int16_t>(box.y + 3 + summaryHeight(viewport));
    const int16_t dockTop = static_cast<int16_t>(headerDivY + 2);
    if (damage.y <= headerDivY) {
        const int16_t headH = static_cast<int16_t>(dockTop - box.y);
        canvas.fillRect(box.x, box.y, box.w, headH, false);
        const int16_t topRuleY = static_cast<int16_t>(box.y + 3);
        canvas.drawHLine(box.x, topRuleY, box.w, true);
        canvas.drawHLine(box.x, static_cast<int16_t>(topRuleY + 1), box.w, true);
        owner_->drawMenuSummary(canvas, font, box);
        const int16_t marginX = compositor::SystemBar::marginXFor(viewport);
        if (box.w > marginX * 2) {
            const int16_t ruleW = static_cast<int16_t>(box.w - marginX * 2);
            canvas.drawDottedHLine(static_cast<int16_t>(box.x + marginX), headerDivY, ruleW, 2, true);
            if (ws) {
                const unsigned pct = owner_->progressPercent(*ws);
                const int16_t fillW = static_cast<int16_t>((static_cast<uint32_t>(ruleW) * pct) / 100u);
                if (fillW > 0) {
                    canvas.fillRect(static_cast<int16_t>(box.x + marginX), headerDivY, fillW, 2, true);
                }
            }
        }
    }
    if (box.bottom() > dockTop) {
        const core::Rect dockBg =
            core::Rect{box.x, dockTop, box.w, static_cast<int16_t>(box.bottom() - dockTop)}.intersect(damage);
        if (!dockBg.empty()) canvas.fillRect(dockBg, false);
    }
    const char* labels[kItemCount] = {
        tr(lang, StrId::kReaderTocShort),
        tr(lang, StrId::kReaderJump),
        tr(lang, StrId::kReaderTypeShort),
        tr(lang, StrId::kReaderBooks),
        tr(lang, StrId::kReaderSleep),
        tr(lang, bookmarked ? StrId::kReaderMarked : StrId::kReaderMark),
    };

    const bool portrait = viewport.h > viewport.w;
    if (portrait) {
        const uint8_t* icons16[kItemCount] = {
            gfx::icons::kList16,
            gfx::icons::kJump16,
            gfx::icons::kType16,
            gfx::icons::kLibrary16,
            gfx::icons::kMoon16,
            bookmarked ? gfx::icons::kBookmarkCheck16 : gfx::icons::kBookmark16,
        };
        const uint8_t prevPx = font.pixelSize();
        font.setTargetPixelSize(12);
        for (uint8_t i = 0; i < kItemCount; ++i) {
            const core::Rect rr = itemRect(viewport, box, i);
            if (!rr.intersects(damage)) continue;
            const bool sel = (i == focus_);
            constexpr bool ink = true;
            if (sel) {
                uikit::drawFocusBox(canvas, rr, 3);
            } else {
                canvas.fillRect(rr, false);
            }
            canvas.drawBitmap1BppProgmem(static_cast<int16_t>(rr.x + 6),
                                         static_cast<int16_t>(rr.y + (rr.h - 16) / 2),
                                         icons16[i], 16, 16, ink);
            int16_t rightLimit = static_cast<int16_t>(rr.right() - 4);
            if (i < 4u) {
                canvas.drawBitmap1BppProgmem(static_cast<int16_t>(rightLimit - 16),
                                             static_cast<int16_t>(rr.y + (rr.h - 16) / 2),
                                             gfx::icons::kChevronRight16, 16, 16, ink);
                rightLimit = static_cast<int16_t>(rightLimit - 20);
            }
            const int16_t tx = static_cast<int16_t>(rr.x + 26);
            if (rightLimit > tx) {
                font.drawTextEllipsis(canvas, tx, static_cast<int16_t>(rr.y + (rr.h - 12) / 2),
                                      static_cast<uint16_t>(rightLimit - tx), labels[i], ink);
            }
        }
        font.setTargetPixelSize(prevPx);
        return;
    }

    // Landscape six-tile icon dock with exact-edge pixel distribution.
    const uint8_t* icons20[kItemCount] = {
        gfx::icons::kToc20,
        gfx::icons::kProgress20,
        gfx::icons::kLayout20,
        gfx::icons::kBook20,
        gfx::icons::kMoon20,
        bookmarked ? gfx::icons::kBookmarkCheck20 : gfx::icons::kBookmark20,
    };
    for (uint8_t i = 0; i < kItemCount; ++i) {
        const core::Rect trRect = itemRect(viewport, box, i);
        if (!trRect.intersects(damage)) continue;
        uikit::drawModeTile(canvas, font, trRect, icons20[i], 20u, labels[i], i == focus_);
    }
}

bool ReaderScreen::ReaderMenuOverlay::onAction(core::Action action, core::DialogResultData& outResult,
                                               bool& outDismissed) {
    outDismissed = false;
    previousFocus_ = focus_;
    switch (action) {
        case core::Action::kPrev:
            focus_ = static_cast<uint8_t>((focus_ + kItemCount - 1u) % kItemCount);
            return true;
        case core::Action::kNext:
            focus_ = static_cast<uint8_t>((focus_ + 1u) % kItemCount);
            return true;
        case core::Action::kConfirm:
            outDismissed = true;
            outResult = {kDlgMenu, static_cast<int16_t>(focus_), true};
            return true;
        case core::Action::kBack:
        case core::Action::kHome:
            outDismissed = true;
            outResult = {kDlgMenu, -1, false};
            return true;
        default:
            return false;
    }
}

// --- ChapterScanTask ---


}  // namespace apps
