#include "utility_screens.h"
#include "utility_screens_internal.h"

#include <cstdio>
#include <cstring>

#include "display_numerals.h"
#include "progmem.h"
#include "qr_code.h"
#include "system_bar.h"

namespace apps {

namespace {
using detail::activeLang;

struct TransferLayout {
    core::Rect content;
    core::Rect qrArea;
    core::Rect leftArea;
    core::Rect badgeRect;
    int16_t divX;
    int16_t marginX;
    uint16_t infoW;
    int16_t badgeH;
    int16_t badgeGap;
    int16_t lineStep;
    int16_t passStep;
    int16_t urlStep;
    int16_t pinLblStep;
    int16_t medH;
    int16_t infoOffsetY;
    bool large;
};

TransferLayout computeTransferLayout(core::Rect viewport, bool hasApPass) {
    TransferLayout l{};
    const int16_t top = compositor::SystemBar::heightFor(viewport);
    l.content = {0, top, viewport.w, static_cast<int16_t>(viewport.h - top)};
    l.large = (viewport.h >= 200);
    l.marginX = compositor::SystemBar::marginXFor(viewport);
    const int16_t maxQrW = static_cast<int16_t>((viewport.w * 40) / 100);
    const int16_t qrSide = l.content.h < maxQrW ? l.content.h : maxQrW;
    l.divX = static_cast<int16_t>(viewport.w - l.marginX - qrSide - l.marginX);
    l.qrArea = {static_cast<int16_t>(l.divX + l.marginX), l.content.y, qrSide, l.content.h};
    l.leftArea = {0, l.content.y, l.divX, l.content.h};
    l.infoW = static_cast<uint16_t>(l.divX > l.marginX * 2 + 16 ? l.divX - l.marginX * 2 : 16);

    l.badgeH = l.large ? 22 : 16;
    l.badgeGap = l.large ? 14 : 3;
    l.lineStep = l.large ? 22 : 13;
    l.passStep = hasApPass ? (l.large ? 22 : 13) : 0;
    l.urlStep = l.large ? 26 : 14;
    l.pinLblStep = l.large ? 16 : 0;
    l.medH = static_cast<int16_t>(gfx::displayNumeralsHeight(gfx::DisplayNumeralSize::kMedium));
    const int16_t infoBlockH = static_cast<int16_t>(
        l.badgeH + l.badgeGap + l.lineStep + l.passStep + l.urlStep + l.pinLblStep + l.medH);
    const int16_t bandBottom = static_cast<int16_t>(viewport.h - (l.large ? 34 : 18));
    const int16_t availableInfoH = static_cast<int16_t>(bandBottom - l.content.y);
    l.infoOffsetY = availableInfoH > infoBlockH ? (availableInfoH - infoBlockH) / 2 : 0;
    l.badgeRect = {l.marginX, static_cast<int16_t>(l.content.y + l.infoOffsetY),
                   static_cast<int16_t>(l.infoW), l.badgeH};
    return l;
}
}  // namespace

// --- TransferScreen ---
const char* TransferScreen::barTitle() const {
    return services::i18n::tr(activeLang(config_), services::i18n::StrId::kTransferTitle);
}

runtime::TransferWorkspace* TransferScreen::workspace() const {
    return arenaRef_ ? arenaRef_->resolve(wsHandle_) : nullptr;
}

void TransferScreen::onEnter(runtime::ScreenContext& ctx) {
    config_ = &ctx.config;
    arenaRef_ = &ctx.arena;
    runtime::TransferWorkspace* ws = ctx.arena.acquireTransfer(core::AppId::kTransfer, &wsHandle_);
    if (ws && ws->pairingPin[0] == '\0') {
        INKSLIP_PGM_STRNCPY(ws->apSsid, INKSLIP_PSTR("InkSlip-AP"), sizeof(ws->apSsid) - 1u);
        INKSLIP_PGM_STRNCPY(ws->apPass, INKSLIP_PSTR("00000000"), sizeof(ws->apPass) - 1u);
        INKSLIP_PGM_STRNCPY(ws->url, INKSLIP_PSTR("http://192.168.4.1"), sizeof(ws->url) - 1u);
        INKSLIP_PGM_STRNCPY(ws->pairingPin, INKSLIP_PSTR("000000"), sizeof(ws->pairingPin) - 1u);
        ws->isApMode = true;
    }
    showWifiQr_ = false;
}

void TransferScreen::onSuspend(runtime::ScreenContext& ctx) {
    (void)ctx.arena.release(wsHandle_);
    arenaRef_ = nullptr;
}

void TransferScreen::onResume(runtime::ScreenContext& ctx) {
    onEnter(ctx);
}

void TransferScreen::onExit(runtime::ScreenContext& ctx) {
    (void)ctx.arena.release(wsHandle_);
    arenaRef_ = nullptr;
}

void TransferScreen::onEvent(const core::Event& ev, runtime::ScreenContext& ctx) {
    config_ = &ctx.config;
    if (ev.type != core::EventType::kAction) return;
    runtime::TransferWorkspace* ws = workspace();
    if (ev.data.action == core::Action::kNext || ev.data.action == core::Action::kPrev) {
        if (ws && ws->isApMode) {
            showWifiQr_ = !showWifiQr_;
            const TransferLayout lay = computeTransferLayout(ctx.compositor.viewport(),
                                                             ws->isApMode && ws->apPass[0] != '\0');
            ctx.compositor.invalidate(lay.qrArea.unite(lay.badgeRect));
        }
    } else if (ev.data.action == core::Action::kBack) {
        ctx.commands.push(core::Command::simple(core::CommandType::kExitTransfer));
    }
}

void TransferScreen::render(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                            core::Rect viewport, core::Rect damage) {
    const auto lang = activeLang(config_);
    using services::i18n::StrId;
    using services::i18n::tr;

    const runtime::TransferWorkspace* ws = workspace();
    if (!ws) return;
    const bool hasApPass = ws->isApMode && ws->apPass[0] != '\0';
    const TransferLayout lay = computeTransferLayout(viewport, hasApPass);

    if (ws->staConnecting) {
        uikit::drawEmptyState(canvas, font, lay.content, gfx::icons::kTransfer24,
                              tr(lang, StrId::kTransferConnecting),
                              ws->staSsid[0] ? ws->staSsid : nullptr);
        return;
    }
    // Vertical 1px divider separating left info from right QR zone (ADR-0022).
    if (lay.divX >= damage.x && lay.divX < damage.right()) {
        canvas.drawVLine(lay.divX, static_cast<int16_t>(lay.content.y + 6),
                         static_cast<int16_t>(lay.content.h - 12), true);
    }

    if (lay.qrArea.intersects(damage)) {
        canvas.fillRect(lay.qrArea, false);
        char payload[96];
        if (showWifiQr_ && ws->isApMode) {
            gfx::QrCode::formatWifiPayload(ws->apSsid, ws->apPass, payload, sizeof(payload));
        } else {
            std::snprintf(payload, sizeof(payload), "%s", ws->url);
        }
        const bool invertQr = config_ && config_->invertDisplayEnabled;
        const char* qrCaption = lay.large ? (showWifiQr_ && ws->isApMode ? "Wi-Fi" : "Web") : nullptr;
        uikit::drawQrCard(canvas, font, lay.qrArea, payload, qrCaption, invertQr);
    }

    if (lay.leftArea.intersects(damage)) {
        const uint8_t prevPx = font.pixelSize();
        font.setTargetPixelSize(12);
        const bool badgeOnly = (damage.intersect(lay.badgeRect) == damage);
        int16_t cy = lay.badgeRect.y;

        canvas.fillRect(lay.badgeRect, true);
        const uint8_t* modeIcon = (showWifiQr_ && ws->isApMode) ? gfx::icons::kWifi16 : gfx::icons::kLink16;
        canvas.drawBitmap1BppProgmem(static_cast<int16_t>(lay.badgeRect.x + 4),
                                     static_cast<int16_t>(lay.badgeRect.y + (lay.badgeH - 16) / 2),
                                     modeIcon, 16, 16, false);
        const char* modeBadge = ws->isApMode
                                    ? tr(lang, showWifiQr_ ? StrId::kTransferQrWifi : StrId::kTransferQrWebAp)
                                    : tr(lang, StrId::kTransferQrWebSta);
        if (lay.infoW > 28) {
            font.drawTextEllipsis(canvas, static_cast<int16_t>(lay.badgeRect.x + 24),
                                  static_cast<int16_t>(lay.badgeRect.y + (lay.badgeH - 12) / 2),
                                  static_cast<uint16_t>(lay.infoW - 28), modeBadge, false);
        }
        if (badgeOnly) {
            font.setTargetPixelSize(prevPx);
            return;
        }
        cy = static_cast<int16_t>(cy + lay.badgeH + lay.badgeGap);

        char line[96];
        INKSLIP_SNPRINTF_P(line, sizeof(line), INKSLIP_PSTR("%s: %s"),
                           tr(lang, ws->isApMode ? StrId::kTransferApLabel : StrId::kTransferLanLabel),
                           ws->isApMode ? ws->apSsid : ws->staIp);
        font.drawTextEllipsis(canvas, lay.marginX, cy, lay.infoW, line, true);
        cy = static_cast<int16_t>(cy + lay.lineStep);

        if (hasApPass) {
            INKSLIP_SNPRINTF_P(line, sizeof(line), INKSLIP_PSTR("%s: %s"),
                               tr(lang, StrId::kTransferPassLabel), ws->apPass);
            font.drawTextEllipsis(canvas, lay.marginX, cy, lay.infoW, line, true);
            cy = static_cast<int16_t>(cy + lay.passStep);
        }

        font.drawTextEllipsis(canvas, lay.marginX, cy, lay.infoW, ws->url, true);
        cy = static_cast<int16_t>(cy + lay.urlStep);

        // Grouped 6-digit Pairing PIN rendered in bold display numerals for instant scanning.
        char pinFmt[16]{};
        if (std::strlen(ws->pairingPin) == 6u) {
            std::snprintf(pinFmt, sizeof(pinFmt), "%.3s %.3s", ws->pairingPin, ws->pairingPin + 3);
        } else {
            std::snprintf(pinFmt, sizeof(pinFmt), "%s", ws->pairingPin);
        }
        const char* pinLbl = tr(lang, StrId::kTransferPinLabel);
        const uint16_t lblW = font.measureText(pinLbl);
        const uint16_t pinW = gfx::measureDisplayNumerals(pinFmt, gfx::DisplayNumeralSize::kMedium);
        if (lay.large) {
            font.drawText(canvas, lay.marginX, cy, pinLbl, true);
            cy = static_cast<int16_t>(cy + 16);
            gfx::drawDisplayNumerals(canvas, lay.marginX, cy, pinFmt, gfx::DisplayNumeralSize::kMedium, true);
            cy = static_cast<int16_t>(cy + lay.medH);
        } else if (static_cast<uint16_t>(lblW + 8u + pinW) <= lay.infoW) {
            font.drawText(canvas, lay.marginX, static_cast<int16_t>(cy + lay.medH - 12), pinLbl, true);
            gfx::drawDisplayNumerals(canvas, static_cast<int16_t>(lay.marginX + static_cast<int16_t>(lblW) + 8),
                                     cy, pinFmt, gfx::DisplayNumeralSize::kMedium, true);
            cy = static_cast<int16_t>(cy + lay.medH);
        } else {
            std::snprintf(line, sizeof(line), "%s: %s", pinLbl, pinFmt);
            font.drawTextEllipsis(canvas, lay.marginX, cy, lay.infoW, line, true);
            cy = static_cast<int16_t>(cy + 14);
        }

        const int16_t hintY = static_cast<int16_t>(viewport.h - (lay.large ? 22 : 13));
        if (hintY > cy + 2) {
            canvas.drawDottedHLine(lay.marginX, static_cast<int16_t>(hintY - 3),
                                   static_cast<int16_t>(lay.infoW), 2, true);
            font.drawTextEllipsis(canvas, lay.marginX, hintY, lay.infoW,
                                  tr(lang, ws->isApMode ? StrId::kTransferSwitchHint : StrId::kTransferBackHint),
                                  true);
        }
        font.setTargetPixelSize(prevPx);
    }
}


}  // namespace apps
