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
    core::Rect infoArea;
    int16_t divX;
    int16_t infoX;
    uint16_t infoW;
    int16_t lineStep;
    int16_t passStep;
    int16_t urlStep;
    int16_t pinLblStep;
    gfx::DisplayNumeralSize pinSize;
    int16_t pinH;
    int16_t infoY;
    bool large;
};

TransferLayout computeTransferLayout(core::Rect viewport, bool ap, bool hasApPass) {
    TransferLayout l{};
    const int16_t top = compositor::SystemBar::heightFor(viewport);
    l.content = {viewport.x, static_cast<int16_t>(viewport.y + top), viewport.w,
                 static_cast<int16_t>(viewport.h - top)};
    l.large = viewport.h >= 200 && viewport.w >= 360;
    const int16_t margin = compositor::SystemBar::marginXFor(viewport);
    const int16_t maxQrW = static_cast<int16_t>((viewport.w * 40) / 100);
    const int16_t qrSide = l.content.h < maxQrW ? l.content.h : maxQrW;
    const int16_t infoWidth = viewport.w - qrSide - 2 * margin;
    l.divX = viewport.x + (ap ? qrSide + 2 * margin : infoWidth);
    l.qrArea = {static_cast<int16_t>((ap ? viewport.x : l.divX) + margin), l.content.y, qrSide, l.content.h};
    l.infoArea = {ap ? l.divX : viewport.x, l.content.y, infoWidth, l.content.h};
    l.infoX = l.infoArea.x + margin;
    l.infoW = static_cast<uint16_t>(infoWidth - margin * 2);

    l.lineStep = l.large ? 26 : 16;
    l.passStep = hasApPass ? l.lineStep : 0;
    l.urlStep = l.large ? 36 : 18;
    l.pinLblStep = l.large ? 20 : 0;
    l.pinSize = l.large ? gfx::DisplayNumeralSize::kMedium150 : gfx::DisplayNumeralSize::kMedium;
    l.pinH = gfx::displayNumeralsHeight(l.pinSize);
    const int16_t infoBlockH = static_cast<int16_t>(
        l.lineStep + l.passStep + l.urlStep + l.pinLblStep + l.pinH);
    const int16_t bandBottom = static_cast<int16_t>(viewport.bottom() - (l.large ? 34 : 18));
    const int16_t availableInfoH = static_cast<int16_t>(bandBottom - l.content.y);
    l.infoY = l.content.y + (availableInfoH > infoBlockH ? (availableInfoH - infoBlockH) / 2 : 0);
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
            const TransferLayout lay = computeTransferLayout(ctx.compositor.viewport(), true,
                                                             ws->apPass[0] != '\0');
            // The mode caption travels with the QR, so the credential column stays untouched.
            ctx.compositor.invalidate(lay.qrArea);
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
    const TransferLayout lay = computeTransferLayout(viewport, ws->isApMode, hasApPass);

    if (ws->staConnecting) {
        uikit::drawEmptyState(canvas, font, lay.content, gfx::icons::kTransfer24,
                              tr(lang, StrId::kTransferConnecting),
                              ws->staSsid[0] ? ws->staSsid : nullptr);
        return;
    }
    // AP pairing starts on the left. A connected LAN shows the address first.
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
            INKSLIP_SNPRINTF_P(payload, sizeof(payload), INKSLIP_PSTR("%s"), ws->url);
        }
        const bool invertQr = config_ && config_->invertDisplayEnabled;
        const char* qrCaption = ws->isApMode
                                    ? tr(lang, showWifiQr_ ? StrId::kTransferQrWifi : StrId::kTransferQrWebAp)
                                    : tr(lang, StrId::kTransferQrWebSta);
        uikit::drawQrCard(canvas, font, lay.qrArea, payload, qrCaption, invertQr);
    }

    if (lay.infoArea.intersects(damage)) {
        const uint8_t prevPx = font.pixelSize();
        font.setTargetPixelSize(12);
        int16_t cy = lay.infoY;
        char line[96];
        const char* netValue = ws->isApMode
                                   ? ws->apSsid
                                   : (ws->staSsid[0] != '\0' ? ws->staSsid : ws->staIp);
        INKSLIP_SNPRINTF_P(line, sizeof(line), INKSLIP_PSTR("%s: %s"),
                           tr(lang, ws->isApMode ? StrId::kTransferApLabel : StrId::kTransferLanLabel),
                           netValue);
        font.drawTextEllipsis(canvas, lay.infoX, cy, lay.infoW, line, true);
        cy = static_cast<int16_t>(cy + lay.lineStep);

        if (hasApPass) {
            INKSLIP_SNPRINTF_P(line, sizeof(line), INKSLIP_PSTR("%s: %s"),
                               tr(lang, StrId::kTransferPassLabel), ws->apPass);
            font.drawTextEllipsis(canvas, lay.infoX, cy, lay.infoW, line, true);
            cy = static_cast<int16_t>(cy + lay.passStep);
        }

        font.drawTextEllipsis(canvas, lay.infoX, cy, lay.infoW, ws->url, true);
        cy = static_cast<int16_t>(cy + lay.urlStep);

        // Grouped 6-digit Pairing PIN rendered in bold display numerals for instant scanning.
        char pinFmt[16]{};
        if (std::strlen(ws->pairingPin) == 6u) {
            INKSLIP_SNPRINTF_P(pinFmt, sizeof(pinFmt), INKSLIP_PSTR("%.3s %.3s"), ws->pairingPin, ws->pairingPin + 3);
        } else {
            INKSLIP_SNPRINTF_P(pinFmt, sizeof(pinFmt), INKSLIP_PSTR("%s"), ws->pairingPin);
        }
        const char* pinLbl = tr(lang, StrId::kTransferPinLabel);
        const uint16_t lblW = font.measureText(pinLbl);
        const uint16_t pinW = gfx::measureDisplayNumerals(pinFmt, lay.pinSize);
        if (lay.large) {
            font.drawText(canvas, lay.infoX, cy, pinLbl, true);
            cy = static_cast<int16_t>(cy + lay.pinLblStep);
            gfx::drawDisplayNumerals(canvas, lay.infoX, cy, pinFmt, lay.pinSize, true);
            cy = static_cast<int16_t>(cy + lay.pinH);
        } else if (static_cast<uint16_t>(lblW + 8u + pinW) <= lay.infoW) {
            font.drawText(canvas, lay.infoX, static_cast<int16_t>(cy + (lay.pinH - 12) / 2), pinLbl, true);
            gfx::drawDisplayNumerals(canvas, static_cast<int16_t>(lay.infoX + static_cast<int16_t>(lblW) + 8),
                                     cy, pinFmt, lay.pinSize, true);
            cy = static_cast<int16_t>(cy + lay.pinH);
        } else {
            INKSLIP_SNPRINTF_P(line, sizeof(line), INKSLIP_PSTR("%s: %s"), pinLbl, pinFmt);
            font.drawTextEllipsis(canvas, lay.infoX, cy, lay.infoW, line, true);
            cy = static_cast<int16_t>(cy + 14);
        }

        const int16_t hintY = static_cast<int16_t>(viewport.bottom() - (lay.large ? 26 : 15));
        if (hintY > cy + 2) {
            canvas.drawDottedHLine(lay.infoX, static_cast<int16_t>(hintY - 3),
                                   static_cast<int16_t>(lay.infoW), 2, true);
            font.drawTextEllipsis(canvas, lay.infoX, hintY, lay.infoW,
                                  tr(lang, ws->isApMode ? StrId::kTransferSwitchHint : StrId::kTransferBackHint),
                                  true);
        }
        font.setTargetPixelSize(prevPx);
    }
}


}  // namespace apps
