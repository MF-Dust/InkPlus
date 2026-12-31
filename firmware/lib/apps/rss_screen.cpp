#include "rss_screen.h"
#include "fhs_paths.h"
#include "icons.h"
#include "system_bar.h"
#include "utf8.h"

namespace apps {
namespace {
using runtime::RssPhase;
using runtime::RssWorkspace;
using runtime::ScreenContext;
using services::i18n::StrId;
using services::i18n::tr;

void showList(RssWorkspace& ws, ScreenContext& ctx, bool articles, uint16_t selected) {
    ws.articles = articles;
    ws.reading = false;
    ws.phase = ws.shownPhase = RssPhase::kIdle;
    const core::Rect curVp = ctx.compositor.viewport();
    const core::Rect listVp = curVp.h > curVp.w ? core::Rect{curVp.x, curVp.y, curVp.h, curVp.w} : curVp;
    const int16_t barH = compositor::SystemBar::heightFor(listVp);
    const core::Rect listArea{listVp.x, static_cast<int16_t>(listVp.y + barH),
                              listVp.w, static_cast<int16_t>(listVp.h - barH)};
    ws.list.configure(listArea, articles ? ws.index.count + 1 : ws.count,
                      articles ? (listVp.h >= 200 ? 26 : 18)
                               : uikit::ListView::spaciousRowHeightFor(listVp));
    ws.list.setSelected(selected);
    ctx.compositor.invalidate(listArea);
}

void loadFeed(RssWorkspace& ws, ScreenContext& ctx) {
    services::rssCachePath(ws.slot, ws.path);
    ws.index.open(ctx.vfs, ws.path, ws.feeds[ws.slot].url);
    showList(ws, ctx, true, ws.index.count ? 1 : 0);
}

bool canUpdate(const ScreenContext& ctx) {
    return ctx.config.wifiSsid[0] && (ctx.state.boardCaps & core::kCapWifi);
}

void requestUpdate(RssWorkspace& ws, ScreenContext& ctx) {
    if (!canUpdate(ctx)) {
        ctx.commands.push(core::Command::toast(tr(services::i18n::langFromConfig(ctx.config.locale),
                                                   StrId::kWeatherErrNoWifi)));
        return;
    }
    ws.shownKb = 0;
    ws.shownPhase = ws.phase = RssPhase::kRequested;
    ctx.compositor.invalidate(ctx.compositor.contentRect());
}

gfx::FontRenderer textFont(const RssWorkspace& ws) {
    gfx::FontRenderer font(ws.font.isOpen() ? &ws.font : nullptr, &ws.emergency);
    font.setTargetPixelSize(ws.fontPx);
    return font;
}

void readPage(RssWorkspace& ws, ScreenContext& ctx, uint16_t offset, bool wantPortrait) {
    const core::Rect curVp = ctx.compositor.viewport();
    const core::Rect targetVp =
        (wantPortrait && curVp.w > curVp.h)
            ? core::Rect{curVp.x, curVp.y, curVp.h, curVp.w}
            : curVp;
    const int16_t barH = compositor::SystemBar::heightFor(targetVp);
    const core::Rect area{targetVp.x, static_cast<int16_t>(targetVp.y + barH),
                          targetVp.w, static_cast<int16_t>(targetVp.h - barH)};
    auto& win = ws.window;
    const size_t left = ws.index.offsets[ws.list.selected()] - offset;
    const size_t want = left < sizeof(win.bytes) ? left : sizeof(win.bytes);
    auto* bytes = reinterpret_cast<uint8_t*>(win.bytes);
    win.length = want;
    const bool ok = want && ctx.vfs.readAt(ws.path, offset, bytes, want) == want;
    if (ok && left > want) {
        // Reserve a lookahead byte and never turn a split UTF-8 scalar into EOF.
        --win.length;
        while (win.length && (bytes[win.length] & 0xc0) == 0x80) --win.length;
        if (win.length && bytes[win.length - 1] == '\r' && bytes[win.length] == '\n') --win.length;
    }
    const int16_t margin = compositor::SystemBar::marginXFor(area);
    ws.fontPx = ctx.config.readingFontSizePx;
    ws.stepPx = ws.fontPx + 3;
    reader::LayoutConfig cfg;
    cfg.maxWidthPx = area.w - margin * 2;
    cfg.maxLines = (area.h - 20) / ws.stepPx;
    cfg.fontPixelSize = ws.fontPx;
    cfg.lineStepPx = ws.stepPx;
    cfg.kinsokuEnabled = ctx.config.kinsokuEnabled;
    cfg.keepAsciiWords = ctx.config.asciiWordWrapEnabled;
    if (ok) {
        const auto font = textFont(ws);
        reader::StreamWindow stream(win);
        reader::TextPaginator(font, cfg).layoutInto(stream, 0, ws.page);
    }
    if (!ok || ws.page.readError || ws.page.decodeError || !ws.page.nextOffset ||
        std::memchr(win.bytes, 0, ws.page.nextOffset)) {
        ws.reading = false;
        ctx.commands.push(core::Command::toast(tr(services::i18n::langFromConfig(ctx.config.locale),
                                                   StrId::kFilesOpenFailed)));
    } else {
        ws.reading = true;
        ws.history[ws.pageNo % ws.kHistory] = offset;
        ws.next = static_cast<uint16_t>(offset + ws.page.nextOffset);
    }
    ctx.compositor.invalidate(area);
}

void startArticle(RssWorkspace& ws, ScreenContext& ctx, bool wantPortrait) {
    if (!ws.font.isOpen()) {
        const char* paths[]{ctx.config.readingFontPath, vfs::kSystemDefaultFont};
        for (const auto* path : paths) {
            if (*path && ws.fontStream.open(ctx.vfs, path) && ws.font.open(&ws.fontStream)) break;
            ws.fontStream.close();
        }
    }
    ws.firstPage = ws.pageNo = 0;
    readPage(ws, ctx, ws.index.offsets[ws.list.selected() - 1], wantPortrait);
}

void drawPage(const RssWorkspace& ws, gfx::Canvas& canvas, const gfx::FontRenderer& ui,
              core::Rect area) {
    const auto font = textFont(ws);
    const int16_t margin = compositor::SystemBar::marginXFor(area);
    const int16_t x = area.x + margin;
    const int16_t width = area.w - 2 * margin;
    for (uint8_t i = 0; i < ws.page.lineCount; ++i) {
        const auto& line = ws.page.lines[i];
        const int16_t ly = static_cast<int16_t>(area.y + 3 + i * ws.stepPx);
        if (!line.hardBreak && width > line.pixelWidth) {
            font.drawTextJustified(canvas, x, ly, static_cast<uint16_t>(width),
                                   ws.window.bytes + line.startOffset, line.byteLen, true);
        } else {
            font.drawText(canvas, x, ly,
                          ws.window.bytes + line.startOffset, line.byteLen, true);
        }
    }
    const unsigned item = ws.list.selected();
    const unsigned start = ws.index.offsets[item - 1];
    const unsigned pct = (ws.next - start) * 100u / (ws.index.offsets[item] - start);
    char status[24];
    INKSLIP_SNPRINTF_P(status, sizeof(status), INKSLIP_PSTR("%u/%u  %u%%"), item, unsigned(ws.index.count), pct);
    const int16_t right = x + width - ui.measureText(status);
    const int16_t y = area.bottom() - 15;
    canvas.drawHLine(x, y - 3, width, true);
    const int16_t fillW = static_cast<int16_t>((static_cast<uint32_t>(width) * pct) / 100u);
    if (fillW > 0) canvas.fillRect(x, y - 3, fillW, 2, true);
    ui.drawText(canvas, right, y, status);
    if (right > x + 6) ui.drawTextEllipsis(canvas, x, y, right - x - 6, ws.index.title(item - 1), true);
}

}  // namespace

core::SleepPolicy RssScreen::sleepPolicy() const {
    const auto* ws = workspace();
    return ws && ws->reading ? core::SleepPolicy::kReader : core::SleepPolicy::kFiles;
}

bool RssScreen::wantsPortrait() const {
    const auto* ws = workspace();
    return ws && ws->reading && portrait_;
}

const char* RssScreen::barTitle() const {
    const auto* ws = workspace();
    return ws && ws->articles ? ws->feeds[ws->slot].name : tr(lang_, StrId::kRssTitle);
}

void RssScreen::onEnter(ScreenContext& ctx) {
    arena_ = &ctx.arena;
    lang_ = services::i18n::langFromConfig(ctx.config.locale);
    portrait_ = (ctx.config.readingOrientation == static_cast<uint8_t>(services::Orientation::kPortrait));
    auto& ws = *arena_->acquireRss(handle_);
    if (ws.config.load(ctx.vfs)) ws.count = ws.config.split(ws.feeds);
    showList(ws, ctx, false, 0);
    if (ws.count && canUpdate(ctx)) {
        requestUpdate(ws, ctx);
    }
}

bool RssScreen::persistBeforeModeChange(ScreenContext& ctx) {
    // Sleep saves the last app before onSuspend. Release the writer first
    // and leave the cached list usable if that save vetoes the transition.
    if (auto* ws = workspace(); ws && ws->update.writing()) {
        ws->update.cancel();
        if (ws->articles) loadFeed(*ws, ctx);
        else showList(*ws, ctx, false, ws->list.selected());
    }
    return true;
}

void RssScreen::onSuspend(ScreenContext& ctx) {
    if (auto* ws = workspace()) {
        std::memset(ws->config.key, 0, sizeof(ws->config.key));
        std::memset(ws->window.bytes, 0, sizeof(ws->window.bytes));
    }
    ctx.arena.release(handle_);  // RssUpdate cancels its writer before reuse.
    arena_ = nullptr;
}

void RssScreen::onEvent(const core::Event& ev, ScreenContext& ctx) {
    auto* active = workspace();
    if (!active) return;
    auto& ws = *active;
    using core::Action;
    const Action a = ev.type == core::EventType::kAction ? ev.data.action : Action::kNone;
    if (!ws.articles && ws.phase != RssPhase::kIdle) {
        // Refresh the first subscription without taking focus from the feed list.
        if (ws.phase == RssPhase::kFailed || ws.phase == RssPhase::kSuccess) {
            ws.fresh = ws.phase == RssPhase::kSuccess;
            ws.phase = ws.shownPhase = RssPhase::kIdle;
            ctx.compositor.invalidate(ctx.compositor.contentRect());
        } else if (a == Action::kConfirm) {
            if (ws.list.selected() == ws.slot) {
                ws.articles = true;
                ctx.compositor.invalidate(ctx.compositor.contentRect());
                return;
            }
            ws.update.cancel();
            ws.phase = ws.shownPhase = RssPhase::kIdle;
        }
    }
    if (ws.articles && ws.phase != RssPhase::kIdle) {
        if (ws.phase == RssPhase::kSuccess || ws.phase == RssPhase::kFailed || a == Action::kBack) {
            if (ws.phase == RssPhase::kFailed) ctx.commands.push(core::Command::toast(tr(lang_, StrId::kRssFailed)));
            ws.update.cancel();
            loadFeed(ws, ctx);
        } else if (ws.phase != ws.shownPhase ||
                   (ws.phase == RssPhase::kDownloading &&
                    (!ws.shownKb || ctx.state.nowMs - ws.lastProgressMs >= 1500u) &&
                    ws.shownKb != (ws.update.received() + 1023u) / 1024u)) {
            ws.shownPhase = ws.phase;
            ws.shownKb = (ws.update.received() + 1023u) / 1024u;
            ws.lastProgressMs = ctx.state.nowMs;
            ctx.compositor.invalidate(ctx.compositor.contentRect());
        }
        return;
    }
    if (a == Action::kBack) {
        if (ws.reading) {
            showList(ws, ctx, true, ws.list.selected());
            if (portrait_) ctx.compositor.invalidateFull(false);
        } else if (ws.articles) {
            showList(ws, ctx, false, ws.slot);
        } else {
            ctx.commands.push(core::Command::simple(core::CommandType::kPopScreen));
        }
        return;
    }
    if (ws.reading) {
        if (a == Action::kPrev) {
            if (ws.pageNo == 0u) {
                ctx.commands.push(core::Command::toast(tr(lang_, StrId::kReaderFirstPage)));
            } else if (ws.pageNo > ws.firstPage) {
                readPage(ws, ctx, ws.history[--ws.pageNo % ws.kHistory], portrait_);
            } else {
                ctx.commands.push(core::Command::toast(tr(lang_, StrId::kRssLimit)));
            }
        } else if (a == Action::kNext && ws.next < ws.index.offsets[ws.list.selected()]) {
            if (++ws.pageNo - ws.firstPage == ws.kHistory) ++ws.firstPage;
            readPage(ws, ctx, ws.next, portrait_);
        } else if (a == Action::kNext || a == Action::kConfirm) {
            if (ws.list.selected() < ws.index.count) {
                ws.list.moveFocus(1);
                startArticle(ws, ctx, portrait_);
                char msg[48]{};
                std::snprintf(msg, sizeof(msg), tr(lang_, StrId::kRssNextArticleFmt),
                              static_cast<unsigned>(ws.list.selected()),
                              static_cast<unsigned>(ws.index.count),
                              ws.index.title(ws.list.selected() - 1));
                ctx.compositor.showToast(msg, ctx.state.nowMs, 1500u);
            } else {
                showList(ws, ctx, true, ws.list.selected());
                if (portrait_) ctx.compositor.invalidateFull(false);
                ctx.commands.push(core::Command::toast(tr(lang_, StrId::kRssEndOfFeed)));
            }
        }
    } else if (a == Action::kNext || a == Action::kPrev) {
        const auto delta = ws.list.moveFocus(a == Action::kNext ? 1 : -1);
        if (delta.changed) ctx.compositor.invalidate(delta.damage);
    } else if (a == Action::kConfirm) {
        if (!ws.count) {
            ctx.commands.push(core::Command::simple(core::CommandType::kEnterTransfer));
        } else if (!ws.articles) {
            const bool refreshed = ws.fresh && ws.slot == ws.list.selected();
            ws.fresh = false;
            ws.slot = ws.list.selected();
            loadFeed(ws, ctx);
            if (!refreshed && (!ws.index.count || canUpdate(ctx))) {
                requestUpdate(ws, ctx);
            }
        } else if (!ws.list.selected()) {
            requestUpdate(ws, ctx);
        } else {
            startArticle(ws, ctx, portrait_);
            if (portrait_) ctx.compositor.invalidateFull(false);
        }
    }
}

void RssScreen::render(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                       core::Rect viewport, core::Rect damage) {
    const auto* ws = workspace();
    if (!ws) return;
    const int16_t barH = compositor::SystemBar::heightFor(viewport);
    const core::Rect contentArea{viewport.x, static_cast<int16_t>(viewport.y + barH),
                                 viewport.w, static_cast<int16_t>(viewport.h - barH)};
    const auto area = ws->reading ? contentArea : ws->list.area();
    if (!area.intersects(damage)) return;
    if (!ws->count) {
        uikit::drawEmptyState(canvas, font, area, gfx::icons::kBookOpen24,
                              tr(lang_, StrId::kRssEmpty), tr(lang_, StrId::kRssSetup));
    } else if (ws->articles && ws->shownPhase != RssPhase::kIdle) {
        const auto phase = ws->shownPhase;
        char progress[64];
        const char* message = tr(lang_, phase == RssPhase::kWaiting ? StrId::kRssWait :
                                      phase == RssPhase::kChecking ? StrId::kRssCheck : StrId::kTransferConnecting);
        if (phase == RssPhase::kDownloading) {
            std::snprintf(progress, sizeof(progress), tr(lang_, StrId::kRssLoad), unsigned(ws->shownKb));
            message = progress;
        }
        uikit::drawEmptyState(canvas, font, area, gfx::icons::kTransfer24,
                              message, ws->feeds[ws->slot].name);
    } else if (ws->reading) {
        drawPage(*ws, canvas, font, contentArea);
    } else {
        char article[sizeof(ws->index.rows[0])];
        ws->list.render(canvas, font, damage, [&](uint16_t i) -> uikit::ListItemView {
            if (!ws->articles) {
                const bool updating = ws->phase != RssPhase::kIdle && i == ws->slot;
                return {ws->feeds[i].name, updating ? tr(lang_, StrId::kWeatherSyncingTag) : nullptr,
                        gfx::icons::kGlobe16, false, true};
            }
            if (!i) return {tr(lang_, StrId::kRssRefresh), nullptr, gfx::icons::kRefreshCw16};
            INKSLIP_SNPRINTF_P(article, sizeof(article), INKSLIP_PSTR("%02u  %s"),
                               static_cast<unsigned>(i), ws->index.title(i - 1));
            return {article, ws->index.date(i - 1)};
        });
    }
}

}  // namespace apps
