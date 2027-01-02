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

// Keep the permanent screen in .bss instead of storing its buffers in the image.
ReaderScreen::ReaderScreen() = default;

unsigned ReaderScreen::progressPercent(const runtime::ReaderWorkspace& ws) const {
    return ws.doc.size() ? static_cast<unsigned>(static_cast<uint64_t>(page_.nextOffset) * 100u /
                                                 ws.doc.size()) : 100u;
}

void ReaderScreen::formatPage(const runtime::ReaderWorkspace& ws, char* out, size_t size) const {
    const auto& index = ws.pageIndex;
    const unsigned long number = currentPage_ + 1u;
    if (!pageKnown_) {
        std::snprintf(out, size, services::i18n::tr(activeLang(cfgRef_), services::i18n::StrId::kReaderIndexingFmt),
                      progressPercent(ws));
    } else if (index.isComplete() && index.indexedPages()) {
        std::snprintf(out, size, "%lu/%lu", number, static_cast<unsigned long>(index.indexedPages()));
    } else {
        std::snprintf(out, size, "P.%lu", number);
    }
}


core::Status ReaderScreen::ChapterScanTask::step(const core::TaskBudget& budget,
                                                 core::TaskProgress& outProgress) {
    if (!arena_) return core::Status::Fail(core::ErrorCode::kCancelled);
    runtime::ReaderWorkspace* ws = arena_->resolve(handle_);
    if (!ws || !ws->doc.isOpen() || !ws->doc.stream()) {
        return core::Status::Fail(core::ErrorCode::kCancelled);
    }
    const uint32_t sliceBytes = budget.maxUnits && budget.maxUnits < 512u ? budget.maxUnits : 512u;
    const uint32_t before = ws->chapters.cursor();
    const bool done = ws->chapters.scanStep(*ws->doc.stream(), sliceBytes);
    outProgress.done = ws->chapters.cursor();
    outProgress.total = ws->doc.size();
    if (!done && ws->chapters.cursor() == before && ws->chapters.cursor() < ws->doc.size()) {
        failed = true;
        return core::Status::Fail(core::ErrorCode::kIoError);
    }
    return core::Status::Ok();
}

core::Status ReaderScreen::FullIndexTask::step(const core::TaskBudget& budget,
                                               core::TaskProgress& outProgress) {
    auto* ws = owner ? owner->workspace() : nullptr;
    if (!ws || !ws->doc.stream()) return core::Status::Fail(core::ErrorCode::kCancelled);
    const auto cfg = owner->buildLayoutConfig(owner->lastViewport_, *owner->cfgRef_, ws->fontId);
    gfx::EmergencyFont fallback;
    gfx::FontRenderer font(ws->externalFont.isOpen() ? &ws->externalFont : nullptr, &fallback);
    font.setTargetPixelSize(cfg.fontPixelSize);
    reader::TextPaginator paginator(font, cfg);
    paginator.setEncoding(ws->doc.encoding());
    auto& index = ws->pageIndex;
    if (paginator.indexHash() != index.layoutHash()) return core::Status::Fail(core::ErrorCode::kCancelled);

    const uint16_t limit = budget.maxUnits && budget.maxUnits < 4u ? budget.maxUnits : 4u;
    const bool backfilling = index.needsBackfill();
    if (seeking) {
        reader::StreamWindow window(*ws->doc.stream());
        for (uint16_t i = 0; i < limit; ++i) {
            const auto page = paginator.layoutPage(window, seekOffset);
            if (page.readError || page.nextOffset <= seekOffset) {
                failed = true;
                break;
            }
            if (index.needsBackfill()) index.recordReplay(seekPage, page);
            if (owner->jumpPage_ ? seekPage + 1u == owner->jumpPage_
                                 : page.nextOffset > owner->currentOffset_) {
                seeking = false;
                found = true;
                break;
            }
            // Seed consecutive back turns on resume or a history miss. Keep
            // the user's own chain intact while catching up to a moving reader.
            if ((!owner->jumpPage_ || owner->previousPending_) &&
                !ws->history.available(owner->currentOffset_)) {
                ws->history.push(seekOffset, page.nextOffset);
            }
            ++seekPage;
            seekOffset = page.nextOffset;
        }
    } else {
        failed = !index.stepIndex(*ws->doc.stream(), paginator, limit) && !isDone();
    }
    if (backfilling && !index.needsBackfill() && index.isComplete()) owner->indexSavePending_ = true;
    outProgress.done = index.nextOffset();
    outProgress.total = ws->doc.size();
    return failed ? core::Status::Fail(core::ErrorCode::kIoError) : core::Status::Ok();
}

bool ReaderScreen::FullIndexTask::isDone() const {
    const auto* ws = owner ? owner->workspace() : nullptr;
    return !ws || !ws->doc.isOpen() ||
           (!seeking && ws->pageIndex.isComplete() && !ws->pageIndex.needsBackfill());
}

bool ReaderScreen::ChapterScanTask::isDone() const {
    if (!arena_) return true;
    const runtime::ReaderWorkspace* ws = arena_->resolve(handle_);
    return !ws || !ws->doc.isOpen() || ws->chapters.isComplete();
}

runtime::ReaderWorkspace* ReaderScreen::workspace() const {
    return arenaRef_ ? arenaRef_->resolve(wsHandle_) : nullptr;
}

const char* ReaderScreen::barTitle() const {
    if (const auto* ws = workspace()) {
        if (ws->doc.isOpen() && ws->doc.title()[0]) {
            return ws->doc.title();
        }
    }
    return services::i18n::tr(activeLang(cfgRef_), services::i18n::StrId::kLauncherReader);
}

bool ReaderScreen::syncStatusTelemetry(const runtime::AppState& state) {
    const auto next = compositor::BatteryIndicator::from(state.batteryValid, state.batteryPct,
                                                         state.batteryVolts, cfgRef_->batteryDisplay);
    const bool changed = !(next == battery_);
    battery_ = next;
    char time[sizeof(clockText_)]{};
    if (state.timeValid) services::formatTime(*cfgRef_, state.utcSeconds, time);
    if (std::strcmp(time, clockText_) == 0) return changed;
    std::memcpy(clockText_, time, sizeof(time));
    return true;
}

void ReaderScreen::loadExternalFont(runtime::ScreenContext& ctx, runtime::ReaderWorkspace* ws) {
    if (!ws) return;
    ws->externalFont.close();
    ws->fontStream.close();
    ws->fontId = 0u;

    const bool preferSarasa = ctx.config.readingFontSizePx >= 16u;
    const char* candidates[]{ctx.config.readingFontPath,
                             preferSarasa ? vfs::kSystemReadingFont : vfs::kSystemDefaultFont,
                             preferSarasa ? vfs::kSystemDefaultFont : vfs::kSystemReadingFont};
    for (const char* path : candidates) {
        if (!path[0]) continue;
        if (ws->fontStream.open(ctx.vfs, path) && ws->externalFont.open(&ws->fontStream)) {
            ws->fontId = core::fnv1a32(path);
            return;
        }
        ws->fontStream.close();
    }
}

void ReaderScreen::mountWorkspaceAndBook(runtime::ScreenContext& ctx, const char* bookPath,
                                         bool preserveOffset) {
    arenaRef_ = &ctx.arena;
    vfsRef_ = &ctx.vfs;
    tasksRef_ = &ctx.tasks;
    screenGeneration_ = ctx.screenGeneration;
    chapterDirection_ = 0;
    indexPending_ = pageKnown_ = indexComplete_ = false;
    previousPending_ = indexSavePending_ = false;
    cfgRef_ = &ctx.config;
    readingRunRef_ = &ctx.readingRun;
    autoTurnRef_ = &ctx.autoTurn;
    syncStatusTelemetry(ctx.state);
    subView_ = SubView::kBody;

    runtime::ReaderWorkspace* ws = ctx.arena.acquireReader(core::AppId::kReader, &wsHandle_);
    showStatusBar_ = ctx.config.readerStatusBarEnabled;
    portrait_ = (ctx.config.readingOrientation == static_cast<uint8_t>(services::Orientation::kPortrait));
    layoutDirty_ = true;
    notifiedAutoTurnCap_ = false;
    saveAfterLayout_ = false;
    page_ = {};

    loadExternalFont(ctx, ws);

    const auto lang = activeLang(cfgRef_);
    using services::i18n::StrId;
    using services::i18n::tr;

    if (ws && bookPath && bookPath[0]) {
        if (bookPath != bookPath_) std::snprintf(bookPath_, sizeof(bookPath_), "%s", bookPath);
        reader::BookRepository repo(ctx.vfs);
        if (repo.openBook(bookPath_, ws->doc, ws->state)) {
            const auto detection = ws->doc.detection();
            if (!ws->doc.size()) {
                ctx.commands.pushToast(tr(lang, StrId::kReaderEmptyBook));
            } else if (detection.encoding == reader::TextEncoding::kUtf32LE ||
                       detection.encoding == reader::TextEncoding::kUtf32BE) {
                ctx.commands.pushToast(tr(lang, StrId::kReaderEncodingUnsupported));
            } else if (detection.suspectedBinary) {
                ctx.commands.pushToast(tr(lang, StrId::kReaderEncodingBinary));
            } else if (detection.invalidUtf8) {
                ctx.commands.pushToast(tr(lang, StrId::kReaderEncodingInvalid));
            }
            if (!preserveOffset || !identity_.matchesContent(ws->doc.identity())) {
                currentOffset_ = ws->state.hasResume() ? ws->state.resumeOffset() : ws->doc.bomBytes();
                returnOffset_ = kNoReturnOffset;
                progressDirty_ = false;
                unsavedTurns_ = 0u;
            }
            identity_ = ws->doc.identity();
            if (currentOffset_ >= ws->doc.size()) currentOffset_ = ws->doc.bomBytes();
            ctx.config.lastBookOffset = currentOffset_;
            ws->chapters.reset(ws->doc.encoding());
            ws->chapters.startNear(currentOffset_);
            restartChapterScan();
            ctx.readingRun.onEnterReader(ctx.state.nowMs);
            lastChapter_ = chapterAt(ws->chapters, currentOffset_);
        }
    }
}

void ReaderScreen::releaseWorkspace(runtime::ScreenContext& ctx) {
    ctx.readingRun.onLeaveReader(ctx.state.nowMs);
    (void)ctx.autoTurn.poll(ctx.state.nowMs, false, false);
    freezeAfterDismiss_ = false;
    jumpPage_ = 0;
    chapterDirection_ = 0;
    ctx.tasks.cancelTask(&chapterTask_);
    chapterTask_.cancel();  // May still be waiting for a slot.
    cancelFullIndex();
    (void)ctx.arena.release(wsHandle_);
    arenaRef_ = nullptr;
    vfsRef_ = nullptr;
    tasksRef_ = nullptr;
    screenGeneration_ = 0u;
}

void ReaderScreen::onEnter(runtime::ScreenContext& ctx) {
    const char* bookPath = ctx.requestedBookPath && ctx.requestedBookPath[0]
                               ? ctx.requestedBookPath : ctx.config.lastBookPath;
    bookPath_[0] = '\0';
    currentOffset_ = 0u;
    currentPage_ = 0u;
    returnOffset_ = kNoReturnOffset;
    progressDirty_ = false;
    unsavedTurns_ = 0u;
    mountWorkspaceAndBook(ctx, bookPath, false);
}

void ReaderScreen::onSuspend(runtime::ScreenContext& ctx) {
    subView_ = SubView::kBody;
    const auto lang = activeLang(&ctx.config);
    if (!persistProgress(ctx)) {
        ctx.commands.pushToast(services::i18n::tr(lang, services::i18n::StrId::kErrorSaveFailed));
    }
    releaseWorkspace(ctx);
}

void ReaderScreen::onResume(runtime::ScreenContext& ctx) {
    if (bookPath_[0] && std::strcmp(ctx.config.lastBookPath, bookPath_) != 0 && !ctx.vfs.exists(bookPath_)) {
        bookPath_[0] = '\0';
        currentOffset_ = 0u;
        currentPage_ = 0u;
        progressDirty_ = false;
        unsavedTurns_ = 0u;
        identity_ = {};
        if (ctx.config.lastBookPath[0] == '\0') {
            if (ctx.commands.pushSimple(core::CommandType::kPopScreen)) return;
        }
    }
    const char* path = bookPath_[0] ? bookPath_ : ctx.config.lastBookPath;
    mountWorkspaceAndBook(ctx, path, progressDirty_ || currentOffset_ > 0u);
}

void ReaderScreen::onExit(runtime::ScreenContext& ctx) {
    subView_ = SubView::kBody;
    (void)persistProgress(ctx);
    releaseWorkspace(ctx);
    bookPath_[0] = '\0';
    returnOffset_ = kNoReturnOffset;
    progressDirty_ = false;
    unsavedTurns_ = 0u;
}

bool ReaderScreen::persistBeforeModeChange(runtime::ScreenContext& ctx) {
    if (!persistProgress(ctx)) return false;
    // A replaceable cache never vetoes a transition. Retry a failed EOF
    // publication here, and save an interrupted scan even without a turn.
    if (auto* ws = workspace()) (void)ws->pageIndex.persist();
    return true;
}

bool ReaderScreen::persistProgress(runtime::ScreenContext& ctx) {
    runtime::ReaderWorkspace* ws = workspace();
    if (!ws || !ws->doc.isOpen()) return true;
    if (progressDirty_) {
        saveAfterLayout_ = false;
        ws->state.setResume(currentOffset_);
        reader::BookRepository repo(ctx.vfs);
        if (!repo.saveBookState(ws->doc.vfsPath(), ws->state, ws->doc.identity())) return false;
        ctx.config.lastBookOffset = currentOffset_;
        unsavedTurns_ = 0u;
        progressDirty_ = false;
    }
    return true;
}

void ReaderScreen::autoSave(runtime::ScreenContext& ctx) {
    if (!persistProgress(ctx)) {
        unsavedTurns_ = 0u;
        ctx.compositor.showToast(services::i18n::tr(activeLang(&ctx.config),
                                 services::i18n::StrId::kErrorSaveFailed), ctx.state.nowMs);
    }
}

void ReaderScreen::positionChanged(runtime::ScreenContext& ctx) {
    progressDirty_ = layoutDirty_ = saveAfterLayout_ = true;
    ctx.readingRun.onPageTurn(ctx.state.nowMs, 1u);
    ctx.compositor.invalidateFull(false);
}

void ReaderScreen::turnTo(runtime::ScreenContext& ctx, uint32_t offset, uint32_t page) {
    if (offset > currentOffset_) workspace()->history.push(currentOffset_, offset);
    currentOffset_ = offset;
    currentPage_ = page;
    positionChanged(ctx);
    // Bound unsaved input even when a busy panel defers layout for many keys.
    if (++unsavedTurns_ >= 5u) autoSave(ctx);
}

void ReaderScreen::jumpToOffset(runtime::ScreenContext& ctx, uint32_t targetOffset, bool recordReturn) {
    runtime::ReaderWorkspace* ws = workspace();
    if (!ws || !ws->doc.isOpen()) return;
    if (ws->doc.stream()) {
        targetOffset = reader::alignOffsetToCharBoundary(*ws->doc.stream(), ws->doc.encoding(),
                                                         targetOffset, ws->doc.bomBytes());
    }
    if (targetOffset == currentOffset_) return;
    if (recordReturn) returnOffset_ = currentOffset_;
    ws->history.clear();
    pageKnown_ = false;
    currentOffset_ = targetOffset;
    if (ws->chapters.startNear(currentOffset_)) restartChapterScan();
    positionChanged(ctx);
}

void ReaderScreen::followChapters(runtime::ScreenContext& ctx, runtime::ReaderWorkspace& ws) {
    // After a read error wait for a fresh navigation request or a successful reflow.
    if (!chapterTask_.bound()) return;
    auto& chapters = ws.chapters;
    const bool follow = subView_ == SubView::kBody ||
                        (subView_ == SubView::kToc && tocFocus_ == TocFocus::kFollowCurrent);
    if (follow && chapters.follow(currentOffset_, ws.doc.size(), chapterDirection_)) {
        restartChapterScan();
        return;
    }
    // Retry busy slots even while the user is browsing a group manually.
    if (!chapterTask_.isDone()) (void)ctx.tasks.schedule(&chapterTask_, ctx.screenGeneration);
    if (!chapterDirection_) return;
    const int16_t current = chapterAt(chapters, currentOffset_);
    if (current == kScanning) return;
    const int target = current + chapterDirection_;
    if (target >= chapters.count() && !chapters.isComplete()) return;
    chapterDirection_ = 0;
    if (target < 0 || target >= chapters.count()) {
        ctx.commands.pushToast(services::i18n::tr(activeLang(cfgRef_), services::i18n::StrId::kReaderNoAdjacent));
        return;
    }
    const auto& chapter = chapters.entry(static_cast<uint16_t>(target));
    jumpToOffset(ctx, chapter.byteOffset);
    ctx.compositor.showToast(chapter.title, ctx.state.nowMs, 1800u);
}

void ReaderScreen::restartChapterScan() {
    tasksRef_->cancelTask(&chapterTask_);
    chapterTask_.bind(arenaRef_, wsHandle_);
    if (!chapterTask_.isDone()) (void)tasksRef_->schedule(&chapterTask_, screenGeneration_);
}

void ReaderScreen::cancelFullIndex() {
    if (tasksRef_) tasksRef_->cancelTask(&fullIndexTask_);
    fullIndexTask_.cancel();
    fullIndexTask_.failed = false;
    previousPending_ = indexSavePending_ = indexPending_ = false;
}

void ReaderScreen::scheduleFullIndex() {
    if (!tasksRef_ || page_.readError || layoutDirty_) return;
    const auto* ws = workspace();
    if (!ws || !ws->doc.stream()) return;
    if (!jumpPage_ && !pageKnown_ && !fullIndexTask_.seeking && ws->pageIndex.beforeWindow(currentOffset_)) {
        fullIndexTask_.seek(ws->pageIndex.checkpointForOffset(currentOffset_, ws->doc.bomBytes()));
    }
    fullIndexTask_.owner = this;
    fullIndexTask_.failed = false;
    // schedule() is idempotent. A full runner is retried on the next tick.
    indexPending_ = !fullIndexTask_.isDone() && !tasksRef_->schedule(&fullIndexTask_, screenGeneration_);
}

void ReaderScreen::locateCurrentPage(const reader::PageIndex& index) {
    if (index.beforeWindow(currentOffset_)) return;
    if (index.indexedPages() && (index.nextOffset() > currentOffset_ || index.isComplete())) {
        currentPage_ = index.cachedPageByOffset(currentOffset_);
        pageKnown_ = true;
        auto& history = workspace()->history;
        if (!history.available(currentOffset_)) {
            // Save the preceding offsets before the background scan evicts them.
            uint32_t first = currentPage_;
            uint32_t offset = 0;
            while (first && currentPage_ - first < history.kCapacity &&
                   index.getPageOffset(first - 1u, offset)) --first;
            for (uint32_t p = first; p < currentPage_; ++p) {
                uint32_t next = currentOffset_;
                if (p + 1u < currentPage_) index.getPageOffset(p + 1u, next);
                history.push(offset, next);
                offset = next;
            }
        }
    }
}

void ReaderScreen::applyEncodingPreference(runtime::ScreenContext& ctx, runtime::ReaderWorkspace& ws,
                                           reader::EncodingPreference pref) {
    const auto lang = activeLang(&ctx.config);
    using services::i18n::StrId;
    using services::i18n::tr;

    ws.state.setPreference(pref);
    ws.doc.setEncodingPreference(pref);
    cancelFullIndex();
    pageKnown_ = false;
    ws.history.clear();
    if (ws.doc.stream()) {
        currentOffset_ = reader::alignOffsetToCharBoundary(*ws.doc.stream(), ws.doc.encoding(),
                                                           currentOffset_, ws.doc.bomBytes());
        ws.state.alignAllOffsets(*ws.doc.stream(), ws.doc.encoding(), ws.doc.bomBytes());
    }
    ws.chapters.reset(ws.doc.encoding());
    ws.chapters.startNear(currentOffset_);
    restartChapterScan();

    progressDirty_ = true;
    layoutDirty_ = true;
    (void)persistProgress(ctx);
    ctx.compositor.invalidateFull(false);
    ctx.commands.pushToast(tr(lang, StrId::kReaderEncodingApplied));
}


void ReaderScreen::advancePageJump(runtime::ScreenContext& ctx, runtime::ReaderWorkspace& ws, bool started) {
    using services::i18n::StrId;
    using services::i18n::tr;
    const auto lang = activeLang(&ctx.config);
    auto& index = ws.pageIndex;
    uint32_t offset = 0;
    char msg[48];
    const bool replayed = fullIndexTask_.found && fullIndexTask_.seekPage + 1u == jumpPage_;
    if (replayed || index.getPageOffset(jumpPage_ - 1u, offset)) {
        if (replayed) offset = fullIndexTask_.seekOffset;
        fullIndexTask_.found = false;
        if (previousPending_) {
            previousPending_ = false;
            jumpPage_ = 0;
            ctx.compositor.dismissToast();
            turnTo(ctx, offset, currentPage_ - 1u);
            return;
        }
        ws.history.clear();
        pageKnown_ = true;
        currentPage_ = jumpPage_ - 1u;
        if (offset != currentOffset_) {
            returnOffset_ = currentOffset_;
            currentOffset_ = offset;
            if (ws.chapters.startNear(currentOffset_)) restartChapterScan();
            positionChanged(ctx);
        }
        std::snprintf(msg, sizeof(msg), tr(lang, StrId::kReaderJumpPageDoneFmt),
                      static_cast<unsigned>(jumpPage_));
        jumpPage_ = 0;
        ctx.compositor.showToast(msg, ctx.state.nowMs);
        return;
    }
    if (started) {
        if (jumpPage_ <= index.indexedPages()) {
            const uint32_t target = jumpPage_ - 1u;
            // On a back turn, recover a group of preceding offsets in one pass.
            const uint32_t lead = previousPending_ ? 8u : 0u;
            fullIndexTask_.seek(index.checkpointForPage(target > lead ? target - lead : 0u, ws.doc.bomBytes()));
        }
        scheduleFullIndex();
    }
    if (index.isComplete() && !fullIndexTask_.seeking) {
        jumpPage_ = 0;
        if (!pageKnown_) scheduleFullIndex();
        ctx.compositor.showToast(tr(lang, StrId::kReaderJumpPastEnd), ctx.state.nowMs);
    } else if (started && previousPending_) {
        jumpHintMs_ = ctx.state.nowMs;
    } else if (started || ctx.state.nowMs - jumpHintMs_ >= 2000u) {
        jumpHintMs_ = ctx.state.nowMs;
        const auto done = fullIndexTask_.seeking ? fullIndexTask_.seekPage : index.indexedPages();
        std::snprintf(msg, sizeof(msg), tr(lang, StrId::kReaderJumpWaitFmt),
                      static_cast<unsigned>(done), static_cast<unsigned>(jumpPage_));
        ctx.compositor.showToast(msg, ctx.state.nowMs, 3000u);
    }
}

void ReaderScreen::previousPage(runtime::ScreenContext& ctx, runtime::ReaderWorkspace& ws) {
    previousPending_ = false;
    if (ws.history.available(currentOffset_)) {
        turnTo(ctx, ws.history.pop(), currentPage_ ? currentPage_ - 1u : 0u);
    } else if (!pageKnown_) {
        // One pending press is enough. Fulfil it when the page number is known.
        previousPending_ = true;
        scheduleFullIndex();
    } else if (currentPage_) {
        uint32_t offset = 0;
        if (ws.pageIndex.getPageOffset(currentPage_ - 1u, offset)) {
            turnTo(ctx, offset, currentPage_ - 1u);
        } else {
            previousPending_ = true;
            jumpPage_ = currentPage_;
            advancePageJump(ctx, ws, true);
        }
    } else {
        ctx.commands.pushToast(services::i18n::tr(activeLang(cfgRef_), services::i18n::StrId::kReaderFirstPage));
    }
}

void ReaderScreen::onEvent(const core::Event& ev, runtime::ScreenContext& ctx) {
    cfgRef_ = &ctx.config;
    readingRunRef_ = &ctx.readingRun;
    autoTurnRef_ = &ctx.autoTurn;
    const bool statusChanged = syncStatusTelemetry(ctx.state);
    runtime::ReaderWorkspace* ws = workspace();
    if (!ws) return;

    const auto lang = activeLang(&ctx.config);
    using services::i18n::StrId;
    using services::i18n::tr;

    const auto vp = ctx.compositor.viewport();
    auto atEndOfBook = [&]() {
        return page_.reachedEof || page_.nextOffset <= currentOffset_ || page_.nextOffset >= ws->doc.size();
    };
    auto invalidateStatus = [&]() {
        if (subView_ != SubView::kBody) return;
        if (ctx.compositor.activeOverlay() == &menuOverlay_) {
            ctx.compositor.invalidate(menuOverlay_.bounds(vp));
        } else if (showStatusBar_) {
            ctx.compositor.invalidate(statusBarBounds(vp));
        }
    };
    if (ev.type == core::EventType::kTick && ws->doc.isOpen()) {
        // The panel can refresh while we commit the newly laid-out page.
        // Never write in render(), or repeatedly retry an I/O failure on idle ticks.
        if (saveAfterLayout_ && !layoutDirty_ && !page_.readError) autoSave(ctx);
        // Both tasks borrow the same file. Retire both before either can
        // complete a pending jump using a missing or removed book.
        if (chapterTask_.failed || fullIndexTask_.failed) {
            ctx.tasks.cancelTask(&chapterTask_);
            chapterTask_.cancel();
            chapterTask_.failed = false;
            cancelFullIndex();
            chapterDirection_ = 0;
            jumpPage_ = 0;
            ctx.compositor.showToast(tr(lang, StrId::kErrorReadError), ctx.state.nowMs);
            return;
        }
        followChapters(ctx, *ws);
    }
    const int16_t chapter = chapterAt(ws->chapters, currentOffset_);
    const bool chapterChanged = chapter != lastChapter_;
    if (statusChanged || chapterChanged) invalidateStatus();
    lastChapter_ = chapter;
    auto sleepNow = [&]() {
        if (!ctx.commands.pushSleep(core::SleepReason::kManual)) {
            ctx.compositor.showToast(tr(lang, StrId::kErrorStandbyFailed), ctx.state.nowMs);
        }
    };

    if (chapterDirection_ && ev.type == core::EventType::kAction) {
        chapterDirection_ = 0;
        ctx.compositor.dismissToast();
        if (ev.data.action == core::Action::kBack) return;
    }
    if ((jumpPage_ || previousPending_) && ev.type == core::EventType::kAction) {
        previousPending_ = false;
        jumpPage_ = 0;
        fullIndexTask_.seeking = fullIndexTask_.found = false;
        scheduleFullIndex();
        ctx.compositor.dismissToast();
        invalidateStatus();
        return;
    }
    if (freezeAfterDismiss_) {
        if (ev.type == core::EventType::kTick) {
            if (!ctx.compositor.lastFlushStatus().ok()) {
                ctx.compositor.showToast(tr(lang, StrId::kErrorStandbyFailed), ctx.state.nowMs);
            } else if (ctx.compositor.hasDamage()) {
                return;
            } else {
                sleepNow(); // The platform waits for panel completion before freezing the frame.
            }
            freezeAfterDismiss_ = false;
            return;
        }
        freezeAfterDismiss_ = false;
    }

    if (ev.type == core::EventType::kTick) {
        if (ws->doc.isOpen()) {
            if (subView_ == SubView::kToc) {
                const auto rows = buildTocRows(ws->chapters, ws->doc.size(), currentOffset_);
                if (chapterChanged || ws->chapters.isComplete() != lastTocComplete_ ||
                    subList_.count() != rows.totalRows() || rows.headerRows() != lastTocHeaders_) {
                    const auto sel = subList_.selected();
                    const bool insertedHeader = rows.headerRows() > lastTocHeaders_;
                    syncSubList(vp);
                    if (tocFocus_ == TocFocus::kFollowCurrent && chapter >= 0) {
                        subList_.setSelected(rows.headerRows() + chapter);
                    } else if (tocFocus_ == TocFocus::kFirstInGroup && rows.chapterCount) {
                        subList_.setSelected(rows.headerRows());
                        tocFocus_ = TocFocus::kManual;
                    } else if (tocFocus_ == TocFocus::kManual && insertedHeader) {
                        subList_.setSelected(sel + 1u);
                    }
                    ctx.compositor.invalidateFull(false);
                }
            }
            ctx.readingRun.tick(ev.timestampMs);
            const bool inReaderBody = !chapterDirection_ && !jumpPage_ && !previousPending_ &&
                                      subView_ == SubView::kBody && !layoutDirty_ && !page_.readError &&
                                      ctx.compositor.activeOverlay() == nullptr;
            const bool wasCap = ctx.autoTurn.stoppedByCap();
            const bool wasEof = ctx.autoTurn.stoppedByEof();
            if (ctx.autoTurn.poll(ev.timestampMs, inReaderBody, atEndOfBook())) {
                turnTo(ctx, page_.nextOffset, currentPage_ + 1u);
            } else if (!wasCap && ctx.autoTurn.stoppedByCap() && !notifiedAutoTurnCap_) {
                notifiedAutoTurnCap_ = true;
                ctx.commands.pushToast(tr(lang, StrId::kReaderAutoTurnCapReached));
                invalidateStatus();
            } else if (!wasEof && ctx.autoTurn.stoppedByEof()) {
                ctx.commands.pushToast(tr(lang, StrId::kReaderAutoTurnStopped));
                invalidateStatus();
            }
        }

        if (layoutDirty_ || !ws->doc.isOpen() || page_.readError) return;
        if (indexPending_) scheduleFullIndex();
        const bool known = pageKnown_;
        if (fullIndexTask_.found && !jumpPage_) {
            currentPage_ = fullIndexTask_.seekPage;
            fullIndexTask_.found = false;
            pageKnown_ = true;
        } else if (!pageKnown_) {
            locateCurrentPage(ws->pageIndex);
        }
        if (ws->pageIndex.isComplete() && (!indexComplete_ || indexSavePending_)) {
            // Publish once, outside rendering. Leave dirty on failure for mode exit.
            indexSavePending_ = false;
            (void)ws->pageIndex.persist();
        }
        if (known != pageKnown_ || indexComplete_ != ws->pageIndex.isComplete()) {
            indexComplete_ = ws->pageIndex.isComplete();
            invalidateStatus();
        }
        if (jumpPage_) advancePageJump(ctx, *ws, false);
        else if (previousPending_ && pageKnown_) previousPage(ctx, *ws);
        return;
    }

    if (ev.type == core::EventType::kDialogResult) {
        if (!ev.data.dialog.accepted) return;
        const int16_t val = ev.data.dialog.value;

        if (ev.data.dialog.requestId == kDlgMenu) {
            switch (val) {
                case 0: {  // TOC (full scrollable list)
                    if (ws->chapters.isComplete() && !ws->chapters.count() && !ws->chapters.hasPrevWindow()) {
                        ctx.commands.pushToast(tr(lang, StrId::kReaderNoChapters));
                    } else {
                        if (!chapterTask_.bound()) restartChapterScan();
                        enterSubView(SubView::kToc, ctx);
                    }
                    break;
                }
                case 1: {  // Jump (Percent / Page / Bookmarks / Prev / Next / Return)
                    const char* items[6] = {
                        tr(lang, StrId::kReaderJumpPercent),
                        tr(lang, StrId::kReaderJumpPage),
                        tr(lang, StrId::kReaderBookmarksTitle),
                        tr(lang, StrId::kReaderPrevChapter),
                        tr(lang, StrId::kReaderNextChapter),
                        tr(lang, StrId::kReaderReturnPrev),
                    };
                    const uint8_t* icons[6] = {
                        gfx::icons::kJump16,
                        gfx::icons::kList16,
                        gfx::icons::kBookmark16,
                        gfx::icons::kList16,
                        gfx::icons::kList16,
                        gfx::icons::kRotateCcw16,
                    };
                    const char* hints[6]{};
                    char retPct[8]{};
                    uint8_t itemCount = 5u;
                    if (returnOffset_ != kNoReturnOffset && returnOffset_ != currentOffset_ &&
                        ws->doc.size() > 0u) {
                        const unsigned pct = static_cast<unsigned>(
                            (static_cast<uint64_t>(returnOffset_) * 100u) / ws->doc.size());
                        std::snprintf(retPct, sizeof(retPct), "%u%%", pct);
                        hints[5] = retPct;
                        itemCount = 6u;
                    }
                    auto* sheet = ctx.overlaySlot.emplace<uikit::ActionSheet>(
                        kDlgJumpMenu, tr(lang, StrId::kReaderJump), items, itemCount, 0u,
                        gfx::icons::kJump16, icons, hints);
                    ctx.compositor.setOverlay(sheet);
                    break;
                }
                case 2:  // Layout (flat single-level panel)
                    enterSubView(SubView::kLayout, ctx);
                    break;
                case 3:  // Books (FilesScreen)
                    ctx.commands.pushApp(core::AppId::kFiles);
                    break;
                case 4:
                    if (ctx.config.standbyMode == static_cast<uint8_t>(services::StandbyMode::kFreezePage)) {
                        ctx.compositor.dismissToast();
                        freezeAfterDismiss_ = true;
                    } else {
                        sleepNow();
                    }
                    break;
                case 5: {  // Bookmark toggle (1-step)
                    if (ws->state.bookmarkCount() >= reader::BookState::kMaxBookmarks &&
                        !ws->state.containsBookmark(currentOffset_)) {
                        ctx.commands.pushToast(tr(lang, StrId::kReaderBookmarkFull));
                        break;
                    }
                    const bool added = ws->state.toggleBookmark(currentOffset_);
                    progressDirty_ = true;
                    if (persistProgress(ctx)) {
                        ctx.commands.pushToast(
                            tr(lang, added ? StrId::kReaderBookmarked : StrId::kReaderBookmarkRemoved));
                    } else {
                        ctx.commands.pushToast(tr(lang, StrId::kErrorSaveFailed));
                    }
                    if (showStatusBar_) ctx.compositor.invalidate(statusBarBounds(vp));
                    break;
                }
            }
        } else if (ev.data.dialog.requestId == kDlgJumpMenu) {
            if (val == 0) {
                const int16_t curPct = ws->doc.size() > 0u
                                           ? static_cast<int16_t>(
                                                 (static_cast<uint64_t>(currentOffset_) * 100u) /
                                                 ws->doc.size())
                                           : 0;
                const int16_t snapped = static_cast<int16_t>(((curPct + 2) / 5) * 5);
                auto* dlg = ctx.overlaySlot.emplace<uikit::StepperDialog>(
                    kDlgJumpPercent, tr(lang, StrId::kReaderJumpPercent), snapped, 0, 100, 5, "%");
                ctx.compositor.setOverlay(dlg);
            } else if (val == 1) {
                const uint32_t maxP = ws->pageIndex.isComplete() ? ws->pageIndex.indexedPages() : 32000u;
                const int16_t cappedMax = maxP > 32000u ? 32000 : static_cast<int16_t>(maxP);
                const int16_t curP = (currentPage_ + 1u) > static_cast<uint32_t>(cappedMax)
                                         ? cappedMax
                                         : static_cast<int16_t>(currentPage_ + 1u);
                auto* dlg = ctx.overlaySlot.emplace<uikit::StepperDialog>(
                    kDlgJumpPage, tr(lang, StrId::kReaderJumpPage), curP, 1, cappedMax, 1, "",
                    uikit::StepperFormat::kPageNumber);
                ctx.compositor.setOverlay(dlg);
            } else if (val == 3 || val == 4) {
                chapterDirection_ = val == 3 ? -1 : 1;
                if (!chapterTask_.bound()) restartChapterScan();
                followChapters(ctx, *ws);
                if (chapterDirection_) ctx.compositor.showToast(tr(lang, StrId::kReaderChapterWait), ctx.state.nowMs);
            } else if (val == 2) {
                if (ws->state.bookmarkCount() == 0u) {
                    ctx.commands.pushToast(tr(lang, StrId::kReaderNoBookmarks));
                } else {
                    enterSubView(SubView::kBookmarks, ctx);
                }
            } else if (val == 5 && returnOffset_ != kNoReturnOffset &&
                       returnOffset_ != currentOffset_) {
                jumpToOffset(ctx, returnOffset_, true);
            }
        } else if (ev.data.dialog.requestId == kDlgJumpPercent) {
            const uint32_t pct = val < 0 ? 0u : (val > 100 ? 100u : static_cast<uint32_t>(val));
            uint32_t targetOff = ws->doc.bomBytes();
            if (ws->doc.size() > ws->doc.bomBytes()) {
                if (pct == 0u) {
                    targetOff = ws->doc.bomBytes();
                } else if (pct >= 100u) {
                    uint32_t lastPageOff = 0u;
                    if (ws->pageIndex.isComplete() && ws->pageIndex.indexedPages() > 0u &&
                        ws->pageIndex.getPageOffset(ws->pageIndex.indexedPages() - 1u, lastPageOff)) {
                        targetOff = lastPageOff;
                    } else {
                        targetOff = ws->doc.size() > 64u ? (ws->doc.size() - 64u) : ws->doc.bomBytes();
                    }
                } else {
                    targetOff = static_cast<uint32_t>(
                        (static_cast<uint64_t>(ws->doc.size()) * pct) / 100u);
                    if (targetOff < ws->doc.bomBytes()) targetOff = ws->doc.bomBytes();
                    if (targetOff >= ws->doc.size()) targetOff = ws->doc.size() - 1u;
                }
            }
            jumpToOffset(ctx, targetOff, true);
            char msg[40];
            std::snprintf(msg, sizeof(msg), tr(lang, StrId::kReaderJumpPercentDoneFmt),
                          static_cast<unsigned>(pct));
            ctx.commands.pushToast(msg);
        } else if (ev.data.dialog.requestId == kDlgJumpPage) {
            if (val > 0 && !page_.readError) {
                fullIndexTask_.seeking = fullIndexTask_.found = false;
                jumpPage_ = static_cast<uint16_t>(val);
                advancePageJump(ctx, *ws, true);
            }
        }
        return;
    }

    if (ev.type != core::EventType::kAction) return;
    if (!ws->doc.isOpen()) {
        if (ev.data.action == core::Action::kConfirm) {
            ctx.commands.pushApp(core::AppId::kFiles);
        } else if (ev.data.action == core::Action::kBack) {
            ctx.commands.pushSimple(core::CommandType::kPopScreen);
        }
        return;
    }

    if (subView_ != SubView::kBody) {
        handleSubViewAction(ev.data.action, ctx);
        return;
    }

    switch (ev.data.action) {
        case core::Action::kNext:
        case core::Action::kPageNext:
        case core::Action::kPrev:
        case core::Action::kPagePrev:
            notifiedAutoTurnCap_ = false;
            // A previous turn can still be waiting for the panel. Resolve that
            // single page before consuming another key, without touching the framebuffer.
            if (layoutDirty_) {
                gfx::EmergencyFont fallback;
                const core::Rect area = (vp.h > vp.w) == portrait_ ? vp : core::Rect{vp.x, vp.y, vp.h, vp.w};
                reflowCurrentPage(gfx::FontRenderer(&fallback), area);
            }
            if (page_.readError) break;
            if (ev.data.action == core::Action::kNext || ev.data.action == core::Action::kPageNext) {
                if (!atEndOfBook()) {
                    turnTo(ctx, page_.nextOffset, currentPage_ + 1u);
                } else {
                    ctx.commands.pushToast(tr(lang, StrId::kReaderEndOfBook));
                }
                break;
            }
            previousPage(ctx, *ws);
            break;
        case core::Action::kConfirm: {
            menuOverlay_.configure(*this);
            ctx.compositor.setOverlay(&menuOverlay_);
            break;
        }
        case core::Action::kBack:
            ctx.commands.pushSimple(core::CommandType::kPopScreen);
            break;
        default:
            break;
    }
}


}  // namespace apps
