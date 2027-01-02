#include "reader_screen.h"
#include "progmem.h"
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
#include <utility>

#include "reader_screen_internal.h"

namespace apps {

using namespace reader_detail;

void ReaderScreen::syncSubList(core::Rect viewport) {
    const int16_t top = compositor::SystemBar::heightFor(viewport);
    const int16_t rowH = uikit::ListView::defaultRowHeightFor(viewport);
    const core::Rect area{viewport.x, static_cast<int16_t>(viewport.y + top),
                          viewport.w, static_cast<int16_t>(viewport.h - top)};
    uint16_t count = 0u;
    if (subView_ == SubView::kToc) {
        if (const auto* ws = workspace()) {
            const auto rows = buildTocRows(ws->chapters, ws->doc.size(), currentOffset_);
            lastTocComplete_ = ws->chapters.isComplete();
            lastTocHeaders_ = rows.headerRows();
            count = rows.totalRows();
        }
    } else if (subView_ == SubView::kBookmarks) {
        if (const auto* ws = workspace()) {
            count = ws->state.bookmarkCount();
        }
    } else if (subView_ == SubView::kLayout) {
        count = kLayoutItemCount;
    }
    subList_.configure(area, count, rowH);
}

void ReaderScreen::enterSubView(SubView view, runtime::ScreenContext& ctx) {
    subView_ = view;
    tocPageMode_ = false;
    tocFocus_ = view == SubView::kToc ? TocFocus::kFollowCurrent : TocFocus::kManual;
    syncSubList(ctx.compositor.viewport());
    const auto* ws = workspace();
    uint16_t initialSel = 0u;
    if (view == SubView::kToc && ws) {
        const auto rows = buildTocRows(ws->chapters, ws->doc.size(), currentOffset_);
        const auto idx = chapterAt(ws->chapters, currentOffset_);
        if (idx >= 0) {
            initialSel = static_cast<uint16_t>(rows.headerRows() + static_cast<uint16_t>(idx));
        } else if (!rows.showScanHere && rows.chapterCount > 0u) {
            initialSel = rows.headerRows();
        }
    } else if (view == SubView::kBookmarks && ws) {
        const uint8_t cnt = ws->state.bookmarkCount();
        for (uint8_t i = 0u; i < cnt; ++i) {
            if (ws->state.bookmarkAt(i) == currentOffset_) {
                initialSel = i;
                break;
            }
        }
    }
    subList_.setSelected(initialSel);
    ctx.compositor.invalidateFull(false);
}

// Book details need two text buffers. Keep them out of page turns and progress saves under LTO.
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
void ReaderScreen::showBookInfo(runtime::ScreenContext& ctx, reader::TextEncoding encoding) {
    const auto lang = activeLang(&ctx.config);
    using services::i18n::StrId;
    using services::i18n::tr;
    char dur[20]{};
    ctx.readingRun.formatDurationWith(dur, sizeof(dur),
                                      services::i18n::durationMinutesFmt(lang),
                                      services::i18n::durationHoursMinutesFmt(lang));
    char body[116]{};
    INKSLIP_SNPRINTF_P(body, sizeof(body), INKSLIP_PSTR("%s: %s\n%s: %s  P:%lu"),
                  tr(lang, StrId::kReaderEncoding),
                  encodingLabel(encoding, lang),
                  tr(lang, StrId::kReaderReadingTimeLabel), dur,
                  static_cast<unsigned long>(ctx.readingRun.pagesTurned()));
    auto* box = ctx.overlaySlot.emplace<uikit::MessageBox>(
        kDlgBookInfo, tr(lang, StrId::kReaderBookInfo), body,
        tr(lang, StrId::kCommonOk), gfx::icons::kInfo16);
    ctx.compositor.setOverlay(box);
}

void ReaderScreen::handleSubViewAction(core::Action action, runtime::ScreenContext& ctx) {
    runtime::ReaderWorkspace* ws = workspace();
    if (!ws) return;
    const auto lang = activeLang(&ctx.config);
    using services::i18n::StrId;
    using services::i18n::tr;

    const int16_t pageStep = subList_.visibleRows() > 0u ? static_cast<int16_t>(subList_.visibleRows()) : 1;
    const auto vp = ctx.compositor.viewport();
    const int16_t headerH = compositor::SystemBar::heightFor(vp);
    auto applyMove = [&](int16_t delta, bool wrap) {
        const auto d = subList_.moveFocus(delta, wrap);
        if (d.changed) {
            ctx.compositor.invalidate(d.damage);
            if (subView_ == SubView::kToc) {
                tocFocus_ = TocFocus::kManual;
                ctx.compositor.invalidate({vp.x, vp.y, vp.w, headerH});
            }
        }
    };

    switch (action) {
        case core::Action::kPrev: {
            if (subView_ == SubView::kToc && tocPageMode_) {
                applyMove(static_cast<int16_t>(-pageStep), false);
            } else {
                applyMove(-1, true);
            }
            break;
        }
        case core::Action::kNext: {
            if (subView_ == SubView::kToc && tocPageMode_) {
                applyMove(pageStep, false);
            } else {
                applyMove(1, true);
            }
            break;
        }
        case core::Action::kPagePrev: {
            if (subView_ == SubView::kToc) {
                applyMove(static_cast<int16_t>(-pageStep), false);
            }
            break;
        }
        case core::Action::kPageNext: {
            if (subView_ == SubView::kToc) {
                applyMove(pageStep, false);
            }
            break;
        }
        case core::Action::kQuickHold: {
            if (subView_ == SubView::kToc && subList_.count() > subList_.visibleRows()) {
                tocFocus_ = TocFocus::kManual;
                tocPageMode_ = !tocPageMode_;
                if (tocPageMode_) {
                    char msg[24]{};
                    std::snprintf(msg, sizeof(msg), tr(lang, StrId::kReaderTocPageModeFmt),
                                  static_cast<unsigned>(pageStep));
                    ctx.compositor.showToast(msg, ctx.state.nowMs, 1500u);
                } else {
                    ctx.compositor.showToast(tr(lang, StrId::kReaderTocSingleMode), ctx.state.nowMs, 1500u);
                }
                ctx.compositor.invalidate({vp.x, vp.y, vp.w, headerH});
            }
            break;
        }
        case core::Action::kBack:
            tocPageMode_ = false;
            subView_ = SubView::kBody;
            ctx.compositor.invalidateFull(false);
            break;
        case core::Action::kConfirm: {
            const uint16_t sel = subList_.selected();
            if (subView_ == SubView::kToc) {
                const auto rows = buildTocRows(ws->chapters, ws->doc.size(), currentOffset_);
                auto& chapters = ws->chapters;
                const bool waitingForGroup = tocFocus_ == TocFocus::kFirstInGroup &&
                                             chapterTask_.bound() && !chapters.isComplete();
                const bool waitingForCurrent = tocFocus_ == TocFocus::kFollowCurrent && !rows.isScanHereRow(sel) &&
                    (chapterAt(chapters, currentOffset_) == kScanning || (!rows.totalRows() && !chapters.isComplete()));
                if (waitingForGroup || waitingForCurrent) {
                    ctx.commands.pushToast(tr(lang, StrId::kReaderScanning));
                    break;
                }
                const auto encoding = ws->doc.encoding();
                const uint32_t target = currentOffset_ > ws->doc.bomBytes() ? currentOffset_ : 0u;
                if ((rows.isScanHereRow(sel) && chapters.jumpWindowTo(encoding, target)) ||
                    (rows.isPrevRow(sel) && chapters.loadPrevWindow(encoding)) ||
                    (rows.isNextRow(sel) && chapters.loadNextWindow(encoding, ws->doc.size()))) {
                    // The scan starts with only navigation rows; wait for a real heading.
                    tocFocus_ = TocFocus::kFirstInGroup;
                    restartChapterScan();
                    syncSubList(vp);
                    subList_.setSelected(0u);
                    ctx.compositor.invalidateFull(false);
                    break;
                }
                const int32_t chIdx = rows.chapterIndexForRow(sel);
                if (chIdx >= 0 && chIdx < ws->chapters.count()) {
                    jumpToOffset(ctx, ws->chapters.entry(static_cast<uint16_t>(chIdx)).byteOffset, true);
                }
                tocPageMode_ = false;
                subView_ = SubView::kBody;
                ctx.compositor.invalidateFull(false);
            } else if (subView_ == SubView::kBookmarks) {
                if (sel < ws->state.bookmarkCount()) {
                    jumpToOffset(ctx, ws->state.bookmarkAt(static_cast<uint8_t>(sel)), true);
                }
                subView_ = SubView::kBody;
                ctx.compositor.invalidateFull(false);
            } else if (subView_ == SubView::kLayout) {
                if (sel <= 3u) cancelFullIndex();
                // Flat in-place cycling/toggling: zero 3rd-level nested dialogs (ADR-0022).
                switch (sel) {
                    case 0: {  // Font Size
                        size_t idx = 0u;
                        for (size_t i = 0; i < services::kReaderFontSizeCount; ++i) {
                            if (services::kReaderFontSizes[i] == ctx.config.readingFontSizePx) {
                                idx = i;
                                break;
                            }
                        }
                        idx = (idx + 1u) % services::kReaderFontSizeCount;
                        ctx.config.readingFontSizePx = services::kReaderFontSizes[idx];
                        loadExternalFont(ctx, ws);
                        layoutDirty_ = true;
                        ctx.commands.pushSimple(core::CommandType::kSaveConfig);
                        ctx.compositor.invalidate(subList_.rowRect(sel));
                        break;
                    }
                    case 1: {  // Layout Preset
                        ctx.config.readingLayout = static_cast<uint8_t>((ctx.config.readingLayout + 1u) % 4u);
                        layoutDirty_ = true;
                        ctx.commands.pushSimple(core::CommandType::kSaveConfig);
                        ctx.compositor.invalidate(subList_.rowRect(sel));
                        break;
                    }
                    case 2: {  // Orientation
                        portrait_ = !portrait_;
                        ctx.config.readingOrientation = portrait_
                                                     ? static_cast<uint8_t>(services::Orientation::kPortrait)
                                                     : static_cast<uint8_t>(services::Orientation::kLandscape);
                        layoutDirty_ = true;
                        ctx.commands.pushSimple(core::CommandType::kSaveConfig);
                        ctx.compositor.invalidateFull(false);
                        break;
                    }
                    case 3: {  // ReaderStatusBar toggle (bound to config.readerStatusBarEnabled)
                        ctx.config.readerStatusBarEnabled = !ctx.config.readerStatusBarEnabled;
                        showStatusBar_ = ctx.config.readerStatusBarEnabled;
                        layoutDirty_ = true;
                        ctx.commands.pushSimple(core::CommandType::kSaveConfig);
                        ctx.compositor.invalidate(subList_.rowRect(sel));
                        break;
                    }
                    case 4: {  // A custom interval cycles directly to Off.
                        size_t idx = services::AutoTurnController::kPresetCount - 1u;
                        const uint16_t curSec = ctx.autoTurn.intervalSeconds();
                        for (size_t i = 0; i < services::AutoTurnController::kPresetCount; ++i) {
                            if (services::AutoTurnController::kPresets[i] == curSec) {
                                idx = i;
                                break;
                            }
                        }
                        idx = (idx + 1u) % services::AutoTurnController::kPresetCount;
                        const uint16_t nextSec = services::AutoTurnController::kPresets[idx];
                        ctx.config.autoTurnIntervalSeconds = static_cast<uint8_t>(nextSec);
                        if (!ctx.commands.pushSimple(core::CommandType::kSaveConfig)) {
                            ctx.compositor.showToast(tr(lang, StrId::kErrorSaveFailed), ctx.state.nowMs);
                        }
                        notifiedAutoTurnCap_ = false;
                        ctx.compositor.invalidate(subList_.rowRect(sel));
                        break;
                    }
                    case 5: {  // Encoding Preference cycle
                        const uint8_t nextPref =
                            static_cast<uint8_t>((static_cast<uint8_t>(ws->state.preference()) + 1u) % 4u);
                        applyEncodingPreference(ctx, *ws, static_cast<reader::EncodingPreference>(nextPref));
                        break;
                    }
                    case 6:
                        showBookInfo(ctx, ws->doc.encoding());
                        break;
                }
            }
            break;
        }
        default:
            break;
    }
}

void ReaderScreen::renderSubView(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                                 core::Rect viewport, core::Rect damage) {
    if (viewport != lastViewport_) {
        lastViewport_ = viewport;
        syncSubList(viewport);
    }
    const auto lang = activeLang(cfgRef_);
    using services::i18n::StrId;
    using services::i18n::tr;
    const runtime::ReaderWorkspace* ws = workspace();

    if (subView_ == SubView::kToc) {
        char countTag[24]{};
        const auto activeChap = ws ? chapterAt(ws->chapters, currentOffset_) : kNoChapter;
        const auto rows = ws ? buildTocRows(ws->chapters, ws->doc.size(), currentOffset_) : TocRows{};
        if (ws) {
            const bool limited = rows.showNext || rows.showPrev || !ws->chapters.isComplete();
            const int32_t selCh = rows.chapterIndexForRow(subList_.selected());
            size_t pos = 0u;
            if (ws->chapters.count() > 0u) {
                if (selCh >= 0) {
                    pos = static_cast<size_t>(INKSLIP_SNPRINTF_P(
                        countTag, sizeof(countTag), INKSLIP_PSTR("%u/%u%s"),
                        static_cast<unsigned>(selCh + 1),
                        static_cast<unsigned>(ws->chapters.count()), limited ? "+" : ""));
                } else {
                    pos = static_cast<size_t>(INKSLIP_SNPRINTF_P(
                        countTag, sizeof(countTag), INKSLIP_PSTR("%u%s"),
                        static_cast<unsigned>(ws->chapters.count()), limited ? "+" : ""));
                }
            }
            if (tocPageMode_ && pos + 4u < sizeof(countTag)) {
                INKSLIP_SNPRINTF_P(countTag + pos, sizeof(countTag) - pos, INKSLIP_PSTR(" x%u"),
                              static_cast<unsigned>(subList_.visibleRows() > 0u ? subList_.visibleRows() : 1u));
            }
        }
        uikit::drawHeaderBar(canvas, font, viewport, tr(lang, StrId::kReaderChaptersTitle), countTag);
        if (ws && !rows.totalRows()) {
            const int16_t top = compositor::SystemBar::heightFor(viewport);
            const core::Rect area{viewport.x, static_cast<int16_t>(viewport.y + top), viewport.w,
                                  static_cast<int16_t>(viewport.h - top)};
            uikit::drawEmptyState(canvas, font, area, nullptr,
                                  tr(lang, ws->chapters.isComplete() ? StrId::kReaderNoChapters
                                                                    : StrId::kReaderScanning), nullptr);
        }
        if (ws && rows.totalRows() > 0u) {
            const gfx::IFontSource* fallback = readerFallbackSource(font);
            const gfx::FontRenderer tocFont =
                viewport.w < 360
                    ? readerChromeFont(ws->externalFont.isOpen()
                                           ? static_cast<const gfx::IFontSource*>(&ws->externalFont)
                                           : nullptr,
                                       font, 12u)
                    : gfx::FontRenderer(ws->externalFont.isOpen()
                                            ? static_cast<const gfx::IFontSource*>(&ws->externalFont)
                                            : fallback,
                                        fallback);
            char pctBuf[8]{};
            subList_.render(canvas, tocFont, damage, [&](uint16_t row) -> uikit::ListItemView {
                if (rows.isScanHereRow(row)) {
                    pctBuf[0] = '\0';
                    if (ws->doc.size() > 0u) {
                        const unsigned pct = static_cast<unsigned>(
                            (static_cast<uint64_t>(currentOffset_) * 100u) / ws->doc.size());
                        INKSLIP_SNPRINTF_P(pctBuf, sizeof(pctBuf), INKSLIP_PSTR("%u%%"), pct);
                    }
                    return uikit::ListItemView::navigation(tr(lang, StrId::kReaderTocScanHere),
                                                           pctBuf[0] ? pctBuf : nullptr,
                                                           gfx::icons::kJump16);
                }
                if (rows.isPrevRow(row)) {
                    return uikit::ListItemView::navigation(tr(lang, StrId::kReaderTocPrevGroup),
                                                           nullptr, gfx::icons::kRotateCcw16);
                }
                if (rows.isNextRow(row)) {
                    return uikit::ListItemView::navigation(tr(lang, StrId::kReaderTocNextGroup),
                                                           nullptr, gfx::icons::kList16);
                }
                const int32_t chIdx = rows.chapterIndexForRow(row);
                const auto& ch = ws->chapters.entry(static_cast<uint16_t>(chIdx));
                pctBuf[0] = '\0';
                if (ws->doc.size() > 0u) {
                    const unsigned pct = static_cast<unsigned>(
                        (static_cast<uint64_t>(ch.byteOffset) * 100u) / ws->doc.size());
                    INKSLIP_SNPRINTF_P(pctBuf, sizeof(pctBuf), INKSLIP_PSTR("%u%%"), pct);
                }
                const bool isCurrent = activeChap >= 0 && chIdx == activeChap;
                if (isCurrent) {
                    if (pctBuf[0]) {
                        return uikit::ListItemView::statusBadge(ch.title, pctBuf,
                                                                gfx::icons::kBookmarkCheck16);
                    }
                    return uikit::ListItemView::plain(ch.title, nullptr,
                                                      gfx::icons::kBookmarkCheck16);
                }
                return uikit::ListItemView::plain(ch.title, pctBuf[0] ? pctBuf : nullptr);
            });
        }
        return;
    }

    if (subView_ == SubView::kBookmarks) {
        const uint8_t cnt = ws ? ws->state.bookmarkCount() : 0u;
        char countTag[16]{};
        INKSLIP_SNPRINTF_P(countTag, sizeof(countTag), INKSLIP_PSTR("%u/%u"),
                      static_cast<unsigned>(cnt),
                      static_cast<unsigned>(reader::BookState::kMaxBookmarks));
        uikit::drawHeaderBar(canvas, font, viewport, tr(lang, StrId::kReaderBookmarksTitle), countTag);
        if (ws && cnt > 0u) {
            const gfx::IFontSource* fallback = readerFallbackSource(font);
            const gfx::FontRenderer bmFont =
                viewport.w < 360
                    ? readerChromeFont(ws->externalFont.isOpen()
                                           ? static_cast<const gfx::IFontSource*>(&ws->externalFont)
                                           : nullptr,
                                       font, 12u)
                    : gfx::FontRenderer(ws->externalFont.isOpen()
                                            ? static_cast<const gfx::IFontSource*>(&ws->externalFont)
                                            : fallback,
                                        fallback);
            char pctBuf[8]{};
            char labelBuf[16]{};
            subList_.render(canvas, bmFont, damage, [&](uint16_t idx) -> uikit::ListItemView {
                const uint32_t off = ws->state.bookmarkAt(static_cast<uint8_t>(idx));
                pctBuf[0] = '\0';
                if (ws->doc.size() > 0u) {
                    const unsigned pct = static_cast<unsigned>(
                        (static_cast<uint64_t>(off) * 100u) / ws->doc.size());
                    INKSLIP_SNPRINTF_P(pctBuf, sizeof(pctBuf), INKSLIP_PSTR("%u%%"), pct);
                }
                const int16_t chIdx = chapterAt(ws->chapters, off);
                const char* label = nullptr;
                if (chIdx >= 0) {
                    label = ws->chapters.entry(chIdx).title;
                } else {
                    INKSLIP_SNPRINTF_P(labelBuf, sizeof(labelBuf), INKSLIP_PSTR("#%u"), static_cast<unsigned>(idx + 1u));
                    label = labelBuf;
                }
                if (off == currentOffset_) {
                    return uikit::ListItemView::statusBadge(label, pctBuf[0] ? pctBuf : nullptr,
                                                            gfx::icons::kBookmarkCheck16);
                }
                return uikit::ListItemView::plain(label, pctBuf[0] ? pctBuf : nullptr,
                                                  gfx::icons::kBookmark16);
            });
        }
        return;
    }

    if (subView_ == SubView::kLayout) {
        uikit::drawHeaderBar(canvas, font, viewport, tr(lang, StrId::kReaderType), nullptr);
        char valBuf[24]{};
        subList_.render(canvas, font, damage, [&](uint16_t idx) -> uikit::ListItemView {
            valBuf[0] = '\0';
            switch (idx) {
                case 0:
                    INKSLIP_SNPRINTF_P(valBuf, sizeof(valBuf), INKSLIP_PSTR("%upx"),
                                  static_cast<unsigned>(cfgRef_ ? cfgRef_->readingFontSizePx : 12u));
                    return uikit::ListItemView::selector(tr(lang, StrId::kSettingsFontSize), valBuf,
                                                         gfx::icons::kType16);
                case 1:
                    return uikit::ListItemView::selector(
                        tr(lang, StrId::kSettingsLayout),
                        layoutPresetLabel(cfgRef_ ? cfgRef_->readingLayout : 0u, lang),
                        gfx::icons::kList16);
                case 2:
                    return uikit::ListItemView::selector(
                        tr(lang, StrId::kSettingsOrientation),
                        tr(lang, portrait_ ? StrId::kSettingsOrientPort : StrId::kSettingsOrientLand),
                        gfx::icons::kRotateCcw16);
                case 3:
                    return uikit::ListItemView::toggle(tr(lang, StrId::kSettingsSystemBar),
                                                       showStatusBar_, gfx::icons::kInfo16);
                case 4: {
                    const uint16_t sec = autoTurnRef_ ? autoTurnRef_->intervalSeconds() : 0u;
                    if (sec == 0u) {
                        INKSLIP_SNPRINTF_P(valBuf, sizeof(valBuf), INKSLIP_PSTR("%s"), tr(lang, StrId::kCommonOff));
                    } else {
                        std::snprintf(valBuf, sizeof(valBuf), tr(lang, StrId::kCommonSecondsFmt),
                                      static_cast<unsigned>(sec));
                    }
                    return uikit::ListItemView::selector(tr(lang, StrId::kSettingsAutoTurn), valBuf,
                                                         gfx::icons::kClock16);
                }
                case 5:
                    return uikit::ListItemView::selector(
                        tr(lang, StrId::kReaderEncoding),
                        encodingPrefLabel(ws ? ws->state.preference() : reader::EncodingPreference::kAuto, lang),
                        gfx::icons::kFile16);
                case 6:
                default:
                    return uikit::ListItemView::navigation(tr(lang, StrId::kReaderBookInfo), nullptr,
                                                           gfx::icons::kInfo16);
            }
        });
    }
}

reader::LayoutConfig ReaderScreen::buildLayoutConfig(core::Rect viewport, const services::Config& cfg,
                                                     uint32_t fontId) const {
    reader::LayoutConfig lc{};
    int16_t padX = 8;
    int16_t lineGap = 3;
    uint8_t paraGap = 3u;
    switch (static_cast<services::LayoutPreset>(cfg.readingLayout)) {
        case services::LayoutPreset::kCompact:
            padX = 4;
            lineGap = 1;
            paraGap = 0u;
            break;
        case services::LayoutPreset::kComfort:
            padX = 12;
            lineGap = 5;
            paraGap = 5u;
            break;
        case services::LayoutPreset::kLarge:
            padX = 10;
            lineGap = 6;
            paraGap = 6u;
            break;
        case services::LayoutPreset::kStandard:
        default:
            padX = 8;
            lineGap = 3;
            paraGap = 3u;
            break;
    }

    const bool compact = (cfg.readingLayout == static_cast<uint8_t>(services::LayoutPreset::kCompact));
    const int16_t top = (viewport.h >= 200) ? (compact ? 6 : 10) : (compact ? 3 : 4);
    const int16_t sbH = statusBarHeightFor(viewport);
    const int16_t bottomReserve = showStatusBar_ ? static_cast<int16_t>(sbH + 2) : 4;
    const int16_t availW = static_cast<int16_t>(viewport.w - 2 * padX);
    const int16_t availH = static_cast<int16_t>(viewport.h - top - bottomReserve);
    lc.fontPixelSize = cfg.readingFontSizePx;
    lc.lineStepPx = static_cast<uint8_t>(cfg.readingFontSizePx + lineGap);
    lc.maxWidthPx = availW > 32 ? static_cast<uint16_t>(availW) : 32u;
    const int16_t lines = availH / lc.lineStepPx;
    lc.maxLines = lines < 1 ? 1u : (lines > reader::PageLayout::kMaxLinesCap
                                        ? reader::PageLayout::kMaxLinesCap
                                        : static_cast<uint8_t>(lines));
    lc.viewportW = static_cast<uint16_t>(viewport.w > 0 ? viewport.w : 0);
    lc.viewportH = static_cast<uint16_t>(viewport.h > 0 ? viewport.h : 0);
    lc.marginX = static_cast<uint8_t>(padX > 0 ? padX : 0);
    lc.marginTop = static_cast<uint8_t>(top);
    lc.marginBottom = static_cast<uint8_t>(bottomReserve);
    lc.paragraphGapPx = paraGap;
    lc.maxHeightPx = availH > static_cast<int16_t>(lc.fontPixelSize)
                         ? static_cast<uint16_t>(availH)
                         : static_cast<uint16_t>(lc.fontPixelSize);
    lc.portrait = portrait_;
    lc.kinsokuEnabled = cfg.kinsokuEnabled;
    lc.keepAsciiWords = cfg.asciiWordWrapEnabled;
    lc.fontIdentity = fontId;
    return lc;
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
void ReaderScreen::openPageIndexForLayout(runtime::ReaderWorkspace& ws, uint32_t idxHash) {
    if (vfsRef_) {
        reader::BookRepository repo(*vfsRef_);
        if (repo.openPageIndex(ws.doc.vfsPath(), ws.pageIndex, ws.doc.identity(),
                               idxHash, ws.doc.bomBytes())) {
            return;
        }
    }
    ws.pageIndex.open(nullptr, nullptr, ws.doc.identity(), idxHash, ws.doc.bomBytes());
}

void ReaderScreen::reflowCurrentPage(reader::StreamWindow& window, const gfx::FontRenderer& font,
                                     core::Rect viewport) {
    runtime::ReaderWorkspace* ws = workspace();
    if (!ws || !ws->doc.isOpen() || !cfgRef_) return;
    const gfx::IFontSource* fallback = readerFallbackSource(font);
    const gfx::FontRenderer activeFont(
        ws->externalFont.isOpen() ? static_cast<const gfx::IFontSource*>(&ws->externalFont)
                                  : fallback,
        fallback);
    activeFont.setTargetPixelSize(cfgRef_->readingFontSizePx);

    const reader::LayoutConfig lc = buildLayoutConfig(viewport, *cfgRef_, ws->fontId);
    reader::TextPaginator paginator(activeFont, lc);
    paginator.setEncoding(ws->doc.encoding());

    const uint32_t idxHash = paginator.indexHash();
    const bool indexChanged = ws->pageIndex.fileSize() != ws->doc.size() ||
                              ws->pageIndex.layoutHash() != idxHash ||
                              lastViewport_ != viewport;
    if (indexChanged) {
        cancelFullIndex();
        // The new layout may reach EOF on its very first frame as well.
        pageKnown_ = indexComplete_ = false;
        ws->history.clear();
        openPageIndexForLayout(*ws, idxHash);
    }
    if (ws->doc.stream()) {
        currentOffset_ = reader::alignOffsetToCharBoundary(*ws->doc.stream(), ws->doc.encoding(),
                                                           currentOffset_, ws->doc.bomBytes());
    }
    paginator.layoutInto(window, currentOffset_, page_);
    ws->pageIndex.appendPage(page_);
    lastViewport_ = viewport;
    layoutDirty_ = false;
    if (page_.readError) {
        cancelFullIndex();
        return;
    }
    if (!chapterTask_.bound()) restartChapterScan();
    // A forward turn while a restored position is being located must not
    // restart the cursor at the beginning on every frame.
    if (pageKnown_ || currentOffset_ == ws->doc.bomBytes() ||
        fullIndexTask_.seekOffset > currentOffset_ || !ws->pageIndex.beforeWindow(currentOffset_)) {
        fullIndexTask_.seeking = fullIndexTask_.found = false;
    }
    if (ws->pageIndex.isComplete() && !indexComplete_) indexSavePending_ = true;
    indexComplete_ = ws->pageIndex.isComplete();
    if (currentOffset_ == ws->doc.bomBytes()) {
        currentPage_ = 0;
        pageKnown_ = true;
    } else {
        locateCurrentPage(ws->pageIndex);
    }
    scheduleFullIndex();
}


void ReaderScreen::render(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                          core::Rect viewport, core::Rect damage) {
    const auto lang = activeLang(cfgRef_);
    using services::i18n::StrId;
    using services::i18n::tr;

    runtime::ReaderWorkspace* ws = workspace();
    if (!ws || !ws->doc.isOpen()) {
        if (viewport.intersects(damage)) {
            uikit::drawEmptyState(canvas, font, viewport, gfx::icons::kBookOpen24,
                                  tr(lang, StrId::kReaderNoBookOpen),
                                  tr(lang, StrId::kReaderNoBookHint));
        }
        return;
    }

    if (subView_ != SubView::kBody) {
        renderSubView(canvas, font, viewport, damage);
        return;
    }

    drawPage(*ws, canvas, font, viewport, damage);
}

void ReaderScreen::drawReaderStatusBar(runtime::ReaderWorkspace& ws, gfx::Canvas& canvas,
                                       const gfx::FontRenderer& font, core::Rect viewport) {
    const auto footer = statusBarBounds(viewport);
    const int16_t sbH = footer.h;
    const int16_t marginX = compositor::SystemBar::marginXFor(viewport);
    const int16_t barY = footer.y;
    const int16_t left = static_cast<int16_t>(viewport.x + marginX);
    canvas.fillRect(footer, false);
    if (viewport.w > marginX * 2) {
        canvas.drawHLine(left, barY, static_cast<int16_t>(viewport.w - marginX * 2), true);
    }

    const uint8_t prevPx = font.pixelSize();
    font.setTargetPixelSize(12);
    const int16_t textY = static_cast<int16_t>(barY + 1 + (sbH - 1 - 12) / 2);
    const unsigned pct = progressPercent(ws);
    const bool wide = viewport.w >= viewport.h;
    if (!wide && viewport.w > marginX * 2) {
        const int16_t ruleW = static_cast<int16_t>(viewport.w - marginX * 2);
        const int16_t fillW = static_cast<int16_t>((static_cast<uint32_t>(ruleW) * pct) / 100u);
        if (fillW > 0) {
            canvas.fillRect(left, barY, fillW, 2, true);
        }
    }

    // Left cluster: micro-icons (bookmark 12x12, auto-turn 12x12) + page/chapter
    int16_t leftX = left;
    if (ws.state.containsBookmark(currentOffset_)) {
        canvas.drawBitmap1BppProgmem(leftX, textY, gfx::icons::kBookmark12, 12, 12, true);
        leftX = static_cast<int16_t>(leftX + 14);
    }
    if (autoTurnRef_ && autoTurnRef_->intervalSeconds() > 0u && !autoTurnRef_->stoppedByEof() &&
        !autoTurnRef_->stoppedByCap()) {
        canvas.drawBitmap1BppProgmem(leftX, textY, gfx::icons::kPlay12, 12, 12, true);
        leftX = static_cast<int16_t>(leftX + 14);
    }

    // The portrait progress rule keeps the full line width available for text.
    int16_t rightEdge = static_cast<int16_t>(viewport.right() - marginX);
    rightEdge = battery_.draw(canvas, font, leftX + 20, rightEdge, textY);
    if (clockText_[0]) {
        const uint16_t cw = font.measureText(clockText_);
        const int16_t cx = static_cast<int16_t>(rightEdge - static_cast<int16_t>(cw));
        if (cx > leftX + 24) {
            font.drawText(canvas, cx, textY, clockText_, true);
            rightEdge = static_cast<int16_t>(cx - 5);
        }
    }
    char pctBuf[8];
    INKSLIP_SNPRINTF_P(pctBuf, sizeof(pctBuf), INKSLIP_PSTR("%u%%"), pct);
    const uint16_t pw = font.measureText(pctBuf);
    const int16_t px = static_cast<int16_t>(rightEdge - static_cast<int16_t>(pw));
    if (px > leftX + 16) {
        font.drawText(canvas, px, textY, pctBuf, true);
        rightEdge = static_cast<int16_t>(px - 5);
    }
    if (wide) {
        const int16_t barW = viewport.w >= 360 ? 76 : 50;
        // Group the bar with its percentage. Give the rest of the line to the chapter.
        const int16_t bx = static_cast<int16_t>(rightEdge - barW);
        if (bx > leftX + 48) {
            uikit::drawProgressBar(canvas, {bx, static_cast<int16_t>(barY + 1 + (sbH - 1 - 5) / 2), barW, 5},
                                   pct, 100u, true);
            rightEdge = static_cast<int16_t>(bx - 6);
        }
    }

    // Left text: page number (+ chapter or title on landscape)
    char page[32];
    formatPage(ws, page, sizeof(page));
    if (rightEdge > leftX + 8) {
        leftX += font.drawTextEllipsis(canvas, leftX, textY, rightEdge - leftX, page, true);
        if (wide && rightEdge > leftX + 34) {
            canvas.drawVLine(leftX + 4, textY + 2, 8, true);
            leftX = static_cast<int16_t>(leftX + 10);
            const int16_t idx = chapterAt(ws.chapters, currentOffset_);
            const gfx::FontRenderer titleFont = readerChromeFont(
                ws.externalFont.isOpen() ? static_cast<const gfx::IFontSource*>(&ws.externalFont)
                                         : nullptr,
                font, 12u);
            titleFont.drawTextEllipsis(canvas, leftX, textY, rightEdge - leftX,
                                       idx >= 0 ? ws.chapters.entry(idx).title : ws.doc.title(), true);
        }
    }
    font.setTargetPixelSize(prevPx);
}

// Keep the read window off the stack for other events and subviews, even with LTO.
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
void ReaderScreen::reflowBeforeTurn(runtime::ReaderWorkspace& ws, core::Rect viewport) {
    gfx::EmergencyFont fallback;
    if ((viewport.h > viewport.w) != portrait_) std::swap(viewport.w, viewport.h);
    reader::StreamWindow window(*ws.doc.stream());
    reflowCurrentPage(window, gfx::FontRenderer(&fallback), viewport);
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
void ReaderScreen::drawPage(runtime::ReaderWorkspace& workspace, gfx::Canvas& canvas,
                            const gfx::FontRenderer& font, core::Rect viewport, core::Rect damage) {
    auto* ws = &workspace;
    // A page that fits in one window needs no second read to paint it.
    reader::StreamWindow win(*ws->doc.stream());
    if (layoutDirty_ || lastViewport_ != viewport) reflowCurrentPage(win, font, viewport);
    if (page_.readError) {
        if (viewport.intersects(damage)) {
            const auto lang = activeLang(cfgRef_);
            using services::i18n::StrId;
            using services::i18n::tr;
            uikit::drawEmptyState(canvas, font, viewport, nullptr,
                                  tr(lang, StrId::kErrorReadError),
                                  tr(lang, StrId::kErrorReadErrorHint));
        }
        return;
    }
    const gfx::IFontSource* fallback = readerFallbackSource(font);
    const gfx::FontRenderer activeFont(
        ws->externalFont.isOpen() ? static_cast<const gfx::IFontSource*>(&ws->externalFont)
                                  : fallback,
        fallback);
    if (!cfgRef_) return;
    const uint8_t targetPx = cfgRef_->readingFontSizePx;
    activeFont.setTargetPixelSize(targetPx);

    const reader::LayoutConfig lc = buildLayoutConfig(viewport, *cfgRef_, ws->fontId);
    const int16_t padX = static_cast<int16_t>(viewport.x + (viewport.w - static_cast<int16_t>(lc.maxWidthPx)) / 2);
    int16_t ly = static_cast<int16_t>(viewport.y + lc.marginTop);

    auto& lineUtf8 = ws->lineUtf8;
    for (uint8_t i = 0; i < page_.lineCount; ++i) {
        const auto& span = page_.lines[i];
        const core::Rect lineRect{padX, ly, static_cast<int16_t>(lc.maxWidthPx),
                                  static_cast<int16_t>(lc.lineStepPx)};
        if (lineRect.intersects(damage)) {
            const uint32_t start = page_.lineStart(i);
            reader::TextDecoder dec(win, ws->doc.encoding(), start);
            size_t outLen = 0;
            reader::DecodedChar ch{};
            while (dec.offset() < start + span.byteLen && dec.next(ch)) {
                if (outLen + 5u > sizeof(lineUtf8)) break;
                outLen += reader::encodeUtf8(ch.codepoint, lineUtf8 + outLen);
            }
            lineUtf8[outLen] = '\0';
            if (outLen > 0u) {
                if (span.justify) {
                    activeFont.drawTextJustified(canvas, padX, ly, lc.maxWidthPx, lineUtf8, outLen, true);
                } else {
                    activeFont.drawText(canvas, padX, ly, lineUtf8, outLen, true);
                }
            }
        }
        ly = static_cast<int16_t>(ly + lc.lineStepPx + (span.hardBreak ? lc.paragraphGapPx : 0u));
    }

    if (showStatusBar_ && statusBarBounds(viewport).intersects(damage)) {
        drawReaderStatusBar(*ws, canvas, font, viewport);
    }
}


}  // namespace apps
