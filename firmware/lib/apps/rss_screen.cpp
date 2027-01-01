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

bool canUpdate(const ScreenContext& ctx) {
    return ctx.config.wifiSsid[0] && (ctx.state.boardCaps & core::kCapWifi);
}

void loadFeed(RssWorkspace& ws, ScreenContext& ctx) {
    // A new packet may have inserted articles ahead of the focused one.
    const uint16_t old = ws.articles ? ws.list.selected() : 0;
    char title[sizeof(ws.index.rows[0])]{};
    char date[6]{};
    const bool byId = ws.index.onDemand();
    if (old) {
        std::strcpy(title, byId ? ws.index.id(old - 1) : ws.index.title(old - 1));
        std::strcpy(date, ws.index.date(old - 1));
    }
    services::rssCachePath(ws.slot, ws.path);
    ws.index.open(ctx.vfs, ws.path, ws.feeds[ws.slot].url);
    uint16_t selected = ws.index.count ? 1 : 0;
    for (uint8_t i = 0; old && byId == ws.index.onDemand() && i < ws.index.count; ++i) {
        if (byId ? !std::strcmp(title, ws.index.id(i)) :
                   (!std::strcmp(title, ws.index.title(i)) && !std::strcmp(date, ws.index.date(i)))) {
            selected = i + 1;
            break;
        }
    }
    ws.offline = !canUpdate(ctx);
    showList(ws, ctx, true, selected);
}

void invalidateStatus(const RssWorkspace& ws, ScreenContext& ctx) {
    if (!ws.articles) ctx.compositor.invalidate(ws.list.rowRect(ws.slot));
    else if (ws.index.count && !ws.fetchingBank) ctx.compositor.invalidate(ws.list.rowRect(0));
    else ctx.compositor.invalidate(ws.list.area());
}

void stopUpdate(RssWorkspace& ws, ScreenContext& ctx) {
    ws.update.cancel();
    ws.phase = ws.shownPhase = RssPhase::kIdle;
    invalidateStatus(ws, ctx);
    ws.fetchingBank = 0;
}

void requestUpdate(RssWorkspace& ws, ScreenContext& ctx) {
    if (!canUpdate(ctx)) {
        ctx.commands.push(core::Command::toast(tr(services::i18n::langFromConfig(ctx.config.locale),
                                                   StrId::kWeatherErrNoWifi)));
        return;
    }
    if (!ws.fetchingBank) {
        ws.attempted |= 1u << ws.slot;
        ws.failed &= ~(1u << ws.slot);
    }
    ws.shownKb = 0;
    ws.shownPhase = ws.phase = RssPhase::kRequested;
    invalidateStatus(ws, ctx);
}

void updateProgress(RssWorkspace& ws, ScreenContext& ctx) {
    const auto kb = (ws.update.received() + 1023u) / 1024u;
    if (ws.phase == ws.shownPhase &&
        (ws.phase != RssPhase::kDownloading || kb == ws.shownKb ||
         (ws.shownKb && ctx.state.nowMs - ws.lastProgressMs < 1500u))) return;
    ws.shownPhase = ws.phase;
    ws.shownKb = ws.phase == RssPhase::kDownloading ? kb : 0;
    ws.lastProgressMs = ctx.state.nowMs;
    invalidateStatus(ws, ctx);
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
    const size_t left = ws.article.end - offset;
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

void startArticle(RssWorkspace& ws, ScreenContext& ctx, bool wantPortrait, bool downloaded = false) {
    const uint16_t row = ws.list.selected();
    if (ws.index.onDemand()) {
        ws.reading = false;
        const auto* id = ws.index.id(row - 1);
        auto& last = ws.lastBank[ws.slot];
        uint8_t bank = 1;
        for (; bank <= 2; ++bank) {
            services::rssCachePath(ws.slot, ws.path, bank);
            if (ws.article.open(ctx.vfs, ws.path, ws.feeds[ws.slot].url, id,
                                ws.window.bytes, sizeof(ws.window.bytes))) break;
        }
        if (bank > 2) {
            if (downloaded || !canUpdate(ctx)) {
                ctx.compositor.invalidate(ws.list.area());
                ctx.commands.push(core::Command::toast(tr(services::i18n::langFromConfig(ctx.config.locale),
                    downloaded ? StrId::kFilesOpenFailed : StrId::kRssOffline)));
                return;
            }
            // After re-entry the in-memory recency hint is gone. Fill the
            // second slot before evicting the sole cached article.
            if (!last && !ctx.vfs.exists(ws.path)) {
                services::rssCachePath(ws.slot, ws.path, 1);
                if (ctx.vfs.exists(ws.path)) last = 1;
            }
            ws.fetchingBank = last == 1 ? 2 : 1;
            requestUpdate(ws, ctx);
            return;
        }
        last = bank;
    } else {
        ws.article = {ws.index.offsets[row - 1], ws.index.offsets[row]};
    }
    if (!ws.font.isOpen()) {
        const char* paths[]{ctx.config.readingFontPath, vfs::kSystemDefaultFont};
        for (const auto* path : paths) {
            if (*path && ws.fontStream.open(ctx.vfs, path) && ws.font.open(&ws.fontStream)) break;
            ws.fontStream.close();
        }
    }
    ws.firstPage = ws.pageNo = 0;
    readPage(ws, ctx, ws.article.start, wantPortrait);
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
    const unsigned start = ws.article.start;
    const unsigned pct = (ws.next - start) * 100u / (ws.article.end - start);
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
        stopUpdate(*ws, ctx);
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
    if (ws.fetchingBank) {
        const auto phase = ws.phase;
        if (phase == RssPhase::kSuccess || phase == RssPhase::kFailed || a == Action::kBack) {
            stopUpdate(ws, ctx);
            if (phase == RssPhase::kSuccess && a != Action::kBack) {
                startArticle(ws, ctx, portrait_, true);
                if (portrait_) ctx.compositor.invalidateFull(false);
            } else if (phase == RssPhase::kFailed) {
                ctx.commands.push(core::Command::toast(tr(lang_, StrId::kRssArticleFailed)));
            }
        } else {
            updateProgress(ws, ctx);
        }
        return;
    }
    if (ws.phase == RssPhase::kSuccess || ws.phase == RssPhase::kFailed) {
        const bool published = ws.phase == RssPhase::kSuccess;
        if (!published) ws.failed |= 1u << ws.slot;
        stopUpdate(ws, ctx);
        if (ws.articles && published) {
            loadFeed(ws, ctx);
            // A confirm queued against the previous list must not open a different article.
            if (a == Action::kConfirm) return;
        }
    } else if (ws.articles && ws.phase != RssPhase::kIdle) {
        if (a == Action::kBack || (a == Action::kConfirm && ws.index.count)) {
            // Reading reuses the network scratch window. Retire the writer first.
            stopUpdate(ws, ctx);
            if (!ws.list.selected() && ws.index.count) {
                ctx.compositor.invalidate(ws.list.setSelected(1).damage);
                return;
            }
            if (a == Action::kBack) return;
        } else {
            updateProgress(ws, ctx);
            if (!ws.index.count) return;
        }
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
        } else if (a == Action::kNext && ws.next < ws.article.end) {
            if (++ws.pageNo - ws.firstPage == ws.kHistory) ++ws.firstPage;
            readPage(ws, ctx, ws.next, portrait_);
        } else if (a == Action::kNext || a == Action::kConfirm) {
            if (ws.list.selected() < ws.index.count) {
                ws.list.moveFocus(1);
                startArticle(ws, ctx, portrait_);
                if (!ws.reading) {
                    if (portrait_) ctx.compositor.invalidateFull(false);
                    return;
                }
                char msg[80]{};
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
            if (ws.phase != RssPhase::kIdle && ws.slot != ws.list.selected()) {
                ws.attempted &= ~(1u << ws.slot);
                stopUpdate(ws, ctx);
            }
            ws.slot = ws.list.selected();
            loadFeed(ws, ctx);
            if (!ws.offline && !(ws.attempted & (1u << ws.slot))) requestUpdate(ws, ctx);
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
        return;
    }
    if (ws->reading) {
        drawPage(*ws, canvas, font, contentArea);
        return;
    }
    const auto phase = ws->shownPhase;
    const bool updating = phase != RssPhase::kIdle;
    const bool failed = ws->failed & (1u << ws->slot);
    char progress[48];
    const char* message = nullptr;
    if (ws->articles && updating) {
        if (phase == RssPhase::kDownloading) {
            std::snprintf(progress, sizeof(progress), tr(lang_, StrId::kRssLoad), unsigned(ws->shownKb));
            message = progress;
        } else {
            message = tr(lang_, phase == RssPhase::kWaiting ? StrId::kRssWait :
                                phase == RssPhase::kChecking ? StrId::kRssCheck : StrId::kTransferConnecting);
        }
    }
    if (ws->articles && (!ws->index.count || ws->fetchingBank)) {
        const auto hint = updating ? StrId::kRssCancelHint :
                          ws->offline ? StrId::kRssWifiHint : StrId::kRssRetry;
        uikit::drawEmptyState(canvas, font, area, gfx::icons::kTransfer24,
                              updating ? message : tr(lang_, failed ? StrId::kRssFailed : StrId::kRssNoCache),
                              tr(lang_, hint));
        return;
    }
    char article[sizeof(ws->index.rows[0])];
    ws->list.render(canvas, font, damage, [&](uint16_t i) -> uikit::ListItemView {
        if (!ws->articles) {
            const char* status = updating && i == ws->slot ? tr(lang_, StrId::kWeatherSyncingTag) :
                                 (ws->failed & (1u << i)) ? tr(lang_, StrId::kRssFailed) : nullptr;
            return {ws->feeds[i].name, status, gfx::icons::kGlobe16, false, true};
        }
        if (!i) {
            if (updating) return {tr(lang_, StrId::kCommonCancel), message, gfx::icons::kRefreshCw16};
            return {tr(lang_, StrId::kRssRefresh), failed ? tr(lang_, StrId::kRssCached) : nullptr,
                    gfx::icons::kRefreshCw16};
        }
        INKSLIP_SNPRINTF_P(article, sizeof(article), INKSLIP_PSTR("%02u  %s"),
                           static_cast<unsigned>(i), ws->index.title(i - 1));
        return {article, ws->index.date(i - 1)};
    });
}

}  // namespace apps
