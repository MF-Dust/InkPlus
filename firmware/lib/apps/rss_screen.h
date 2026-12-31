#pragma once

#include "i18n_generated.h"
#include "screen.h"

namespace apps {

class RssScreen final : public runtime::IScreen {
public:
    core::AppId appId() const override { return core::AppId::kRss; }
    core::SleepPolicy sleepPolicy() const override;
    bool wantsPortrait() const override;
    const char* barTitle() const override;
    void onEnter(runtime::ScreenContext& ctx) override;
    bool persistBeforeModeChange(runtime::ScreenContext& ctx) override;
    void onSuspend(runtime::ScreenContext& ctx) override;
    void onResume(runtime::ScreenContext& ctx) override { onEnter(ctx); }
    void onExit(runtime::ScreenContext& ctx) override { onSuspend(ctx); }
    void onEvent(const core::Event& ev, runtime::ScreenContext& ctx) override;
    void render(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                core::Rect viewport, core::Rect damage) override;

private:
    runtime::RssWorkspace* workspace() const { return arena_ ? arena_->resolve(handle_) : nullptr; }
    runtime::WorkArena* arena_ = nullptr;
    runtime::ArenaHandle<runtime::RssWorkspace> handle_{};
    services::i18n::Lang lang_{};
    bool portrait_ = false;
};

}  // namespace apps
