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

private:
    enum class SubView : uint8_t {
        kBody = 0,
        kToc,
        kLayout,
        kBookmarks,
    };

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
    void reflowCurrentPage(const gfx::FontRenderer& font, core::Rect viewport);
    bool persistProgress(runtime::ScreenContext& ctx);
    void advancePageJump(runtime::ScreenContext& ctx, runtime::ReaderWorkspace& ws, bool started);
    void turnTo(runtime::ScreenContext& ctx, uint32_t offset, uint32_t page);
    void jumpToOffset(runtime::ScreenContext& ctx, uint32_t targetOffset, bool recordReturn = true);
    void restartChapterScan(runtime::ScreenContext& ctx, runtime::ReaderWorkspace& ws);
    void applyEncodingPreference(runtime::ScreenContext& ctx, runtime::ReaderWorkspace& ws,
                                 reader::EncodingPreference pref);

    class ChapterScanTask final : public core::ICooperativeTask {
    public:
        void bind(runtime::WorkArena* arena, runtime::ArenaHandle<runtime::ReaderWorkspace> handle) {
            arena_ = arena;
            handle_ = handle;
            cancelled_ = false;
        }
        const char* name() const override { return "chapter_scan"; }
        core::Status step(const core::TaskBudget& budget, core::TaskProgress& outProgress) override;
        bool isDone() const override;
        void cancel() override {
            cancelled_ = true;
            arena_ = nullptr;
            handle_.reset();
        }

    private:
        runtime::WorkArena* arena_ = nullptr;
        runtime::ArenaHandle<runtime::ReaderWorkspace> handle_{};
        bool cancelled_ = false;
    };

    runtime::WorkArena* arenaRef_ = nullptr;
    vfs::MountTable* vfsRef_ = nullptr;
    runtime::ArenaHandle<runtime::ReaderWorkspace> wsHandle_{};
    ChapterScanTask chapterTask_{};
    ReaderMenuOverlay menuOverlay_{};
    uikit::ListView subList_{};
    SubView subView_ = SubView::kBody;
    const services::Config* cfgRef_ = nullptr;
    const services::ReadingRun* readingRunRef_ = nullptr;
    const services::AutoTurnController* autoTurnRef_ = nullptr;
    reader::BookIdentity identity_{};
    char bookPath_[128]{};
    char clockText_[9]{};
    compositor::BatteryIndicator battery_{};
    bool freezeAfterDismiss_ = false;
    bool showStatusBar_ = true;
    bool portrait_ = false;
    bool layoutDirty_ = true;
    bool progressDirty_ = false;
    bool notifiedAutoTurnCap_ = false;
    bool tocPageMode_ = false;
    bool lastTocComplete_ = false;
    uint16_t lastTocChapters_ = 0u;
    uint32_t currentOffset_ = 0u;
    uint32_t currentPage_ = 0u;
    uint32_t returnOffset_ = kNoReturnOffset;
    int16_t lastChapter_ = -1;
    uint16_t jumpPage_ = 0; // one-based; zero cancels
    uint32_t jumpHintMs_ = 0;
    uint32_t lastTurnMs_ = 0;
    uint8_t unsavedTurns_ = 0u;
    core::Rect lastViewport_{};
    reader::PageLayout page_{};
};

}  // namespace apps
