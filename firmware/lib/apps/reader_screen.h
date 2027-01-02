#pragma once

#include "layer.h"
#include "screen.h"
#include "text_paginator.h"
#include "widgets.h"

namespace apps {

class ReaderScreen final : public runtime::IScreen {
public:
    ReaderScreen();
    core::AppId appId() const override { return core::AppId::kReader; }
    core::SleepPolicy sleepPolicy() const override { return core::SleepPolicy::kReader; }
    // ReaderScreen disables global L1 SystemBar and owns bottom ReaderStatusBar (ADR-0022).
    bool wantsSystemBar() const override { return false; }
    bool wantsPortrait() const override { return portrait_; }
    bool wantsQuickHold() const override {
        return subView_ == SubView::kToc && subList_.count() > subList_.visibleRows();
    }
    const char* barTitle() const override;

    void onEnter(runtime::ScreenContext& ctx) override;
    void onSuspend(runtime::ScreenContext& ctx) override;
    void onResume(runtime::ScreenContext& ctx) override;
    void onExit(runtime::ScreenContext& ctx) override;
    bool persistBeforeModeChange(runtime::ScreenContext& ctx) override;
    void onEvent(const core::Event& ev, runtime::ScreenContext& ctx) override;
    void render(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                core::Rect viewport, core::Rect damage) override;

    uint32_t currentOffset() const { return currentOffset_; }
    uint32_t currentPage() const { return currentPage_; }
    bool hasPendingUnsavedProgress() const { return progressDirty_; }
    bool hasReadError() const { return page_.readError; }
#if defined(UNIT_TEST)
    uint32_t replayedPagesForTest = 0;  // Excludes background indexing and foreground rendering.
#endif

private:
    enum class SubView : uint8_t {
        kBody = 0,
        kToc,
        kLayout,
        kBookmarks,
    };

    enum class TocFocus : uint8_t { kManual, kFollowCurrent, kFirstInGroup };

    // The menu borrows its owning Screen, never a pointer into WorkArena.
    class ReaderMenuOverlay final : public compositor::IOverlay {
    public:
        static constexpr uint8_t kItemCount = 6u;

        void configure(const ReaderScreen& owner) {
            owner_ = &owner;
            focus_ = 0u;
        }

        core::Rect bounds(core::Rect viewport) const override;
        core::Rect actionDamage(core::Rect viewport) const override;
        bool opaque() const override { return owner_ != nullptr; }
        void render(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                    core::Rect viewport, core::Rect damage) override;
        bool onAction(core::Action action, core::DialogResultData& outResult, bool& outDismissed) override;

    private:
        static core::Rect itemRect(core::Rect viewport, core::Rect box, uint8_t index);
        const ReaderScreen* owner_ = nullptr;
        uint8_t focus_ = 0u;
        uint8_t previousFocus_ = 0u;
    };

    static constexpr uint16_t kDlgMenu = 301u;
    static constexpr uint16_t kDlgJumpMenu = 304u;
    static constexpr uint16_t kDlgJumpPercent = 305u;
    static constexpr uint16_t kDlgJumpPage = 306u;
    static constexpr uint16_t kDlgBookInfo = 311u;
    static constexpr uint32_t kNoReturnOffset = 0xFFFFFFFFu;

    runtime::ReaderWorkspace* workspace() const;
    void mountWorkspaceAndBook(runtime::ScreenContext& ctx, const char* bookPath, bool preserveOffset);
    void releaseWorkspace(runtime::ScreenContext& ctx);
    void loadExternalFont(runtime::ScreenContext& ctx, runtime::ReaderWorkspace* ws);
    void drawMenuSummary(gfx::Canvas& canvas, const gfx::FontRenderer& font, core::Rect box) const;
    unsigned progressPercent(const runtime::ReaderWorkspace& ws) const;
    void formatPage(const runtime::ReaderWorkspace& ws, char* out, size_t size) const;
    bool syncStatusTelemetry(const runtime::AppState& state);
    void enterSubView(SubView view, runtime::ScreenContext& ctx);
    void syncSubList(core::Rect viewport);
    static void showBookInfo(runtime::ScreenContext& ctx, reader::TextEncoding encoding);
    void handleSubViewAction(core::Action action, runtime::ScreenContext& ctx);
    void renderSubView(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                       core::Rect viewport, core::Rect damage);
    reader::LayoutConfig buildLayoutConfig(core::Rect viewport, const services::Config& cfg,
                                           uint32_t fontId) const;
    void drawPage(runtime::ReaderWorkspace& ws, gfx::Canvas& canvas, const gfx::FontRenderer& font,
                  core::Rect viewport, core::Rect damage);
    void drawReaderStatusBar(runtime::ReaderWorkspace& ws, gfx::Canvas& canvas,
                             const gfx::FontRenderer& font, core::Rect viewport);
    void openPageIndexForLayout(runtime::ReaderWorkspace& ws, uint32_t idxHash);
    void reflowCurrentPage(reader::StreamWindow& window, const gfx::FontRenderer& font, core::Rect viewport);
    void reflowBeforeTurn(runtime::ReaderWorkspace& ws, core::Rect viewport);
    bool persistProgress(runtime::ScreenContext& ctx);
    void positionChanged(runtime::ScreenContext& ctx);
    void autoSave(runtime::ScreenContext& ctx);
    void previousPage(runtime::ScreenContext& ctx, runtime::ReaderWorkspace& ws);
    void advancePageJump(runtime::ScreenContext& ctx, runtime::ReaderWorkspace& ws, bool started);
    void turnTo(runtime::ScreenContext& ctx, uint32_t offset, uint32_t page);
    void jumpToOffset(runtime::ScreenContext& ctx, uint32_t targetOffset, bool recordReturn = true);
    void followChapters(runtime::ScreenContext& ctx, runtime::ReaderWorkspace& ws);
    void restartChapterScan();
    void scheduleFullIndex();
    void cancelFullIndex();
    void locateCurrentPage(const reader::PageIndex& index);
    void applyEncodingPreference(runtime::ScreenContext& ctx, runtime::ReaderWorkspace& ws,
                                 reader::EncodingPreference pref);

    class ChapterScanTask final : public core::ICooperativeTask {
    public:
        void bind(runtime::WorkArena* arena, runtime::ArenaHandle<runtime::ReaderWorkspace> handle) {
            arena_ = arena;
            handle_ = handle;
            failed = false;
        }
        bool bound() const { return arena_ != nullptr; }
        const char* name() const override { return "chapter_scan"; }
        core::Status step(const core::TaskBudget& budget, core::TaskProgress& outProgress) override;
        bool isDone() const override;
        void cancel() override {
            arena_ = nullptr;
            handle_.reset();
        }
        bool failed = false;

    private:
        runtime::WorkArena* arena_ = nullptr;
        runtime::ArenaHandle<runtime::ReaderWorkspace> handle_{};
    };

    // A lookup before the ring replays pagination with a single cursor.
    // It shares the full scan's task slot and never rewinds the saved window.
    struct FullIndexTask final : core::ICooperativeTask {
        const char* name() const override { return "book_index"; }
        core::Status step(const core::TaskBudget& budget, core::TaskProgress& outProgress) override;
        bool isDone() const override;
        void cancel() override { owner = nullptr; seeking = found = false; }
        void seek(reader::PageIndex::Cursor cursor) {
            seekOffset = cursor.offset;
            seekPage = cursor.page;
            seeking = true;
            found = false;
        }

        ReaderScreen* owner = nullptr;  // Resolve the Screen's generation-checked workspace per slice.
        uint32_t seekOffset = 0;
        uint32_t seekPage = 0;
        bool seeking = false;
        bool found = false;
        bool failed = false;
    };

    runtime::WorkArena* arenaRef_ = nullptr;
    vfs::MountTable* vfsRef_ = nullptr;
    core::TaskRunner* tasksRef_ = nullptr;
    runtime::ArenaHandle<runtime::ReaderWorkspace> wsHandle_{};
    ChapterScanTask chapterTask_{};
    FullIndexTask fullIndexTask_{};
    uint32_t screenGeneration_ = 0u;
    bool indexPending_ = false;
    bool pageKnown_ = false;
    bool indexComplete_ = false;
    ReaderMenuOverlay menuOverlay_{};
    uikit::ListView subList_{};
    SubView subView_ = SubView::kBody;
    const services::Config* cfgRef_ = nullptr;
    const services::ReadingRun* readingRunRef_ = nullptr;
    const services::AutoTurnController* autoTurnRef_ = nullptr;
    reader::BookIdentity identity_{};
    char bookPath_[vfs::MountTable::kMaxPathLen]{};
    char clockText_[9]{};
    compositor::BatteryIndicator battery_{};
    bool freezeAfterDismiss_ = false;
    bool showStatusBar_ = true;
    bool portrait_ = false;
    bool layoutDirty_ = true;
    bool progressDirty_ = false;
    bool saveAfterLayout_ = false;
    bool notifiedAutoTurnCap_ = false;
    bool tocPageMode_ = false;
    TocFocus tocFocus_ = TocFocus::kManual;
    bool lastTocComplete_ = false;
    uint8_t lastTocHeaders_ = 0;
    uint32_t currentOffset_ = 0u;
    uint32_t currentPage_ = 0u;
    uint32_t returnOffset_ = kNoReturnOffset;
    int16_t lastChapter_ = -1;
    int8_t chapterDirection_ = 0;
    bool previousPending_ = false;
    bool indexSavePending_ = false;
    uint32_t jumpPage_ = 0; // one-based; zero cancels
    uint32_t jumpHintMs_ = 0;
    uint8_t unsavedTurns_ = 0u;
    core::Rect lastViewport_{};
    reader::PageLayout page_{};
};

}  // namespace apps
