#pragma once

#include "chapter_scanner.h"
#include "config_generated.h"
#include "font_renderer.h"
#include "i18n_generated.h"
#include "text_encoding.h"

namespace apps::reader_detail {

constexpr int16_t kStatusBarH = 16;
constexpr int16_t kLargeStatusBarH = 20;
constexpr uint16_t kLayoutItemCount = 7u;

inline int16_t statusBarHeightFor(core::Rect viewport) {
    return viewport.h >= 200 ? kLargeStatusBarH : kStatusBarH;
}

inline core::Rect statusBarBounds(core::Rect viewport) {
    const int16_t h = statusBarHeightFor(viewport);
    return {viewport.x, static_cast<int16_t>(viewport.bottom() - h), viewport.w, h};
}

inline services::i18n::Lang activeLang(const services::Config* cfg) {
    return services::i18n::langFromConfig(cfg ? cfg->locale : 0u);
}

inline const char* encodingLabel(reader::TextEncoding enc, services::i18n::Lang lang) {
    using services::i18n::StrId;
    using services::i18n::tr;
    switch (enc) {
        case reader::TextEncoding::kUtf16LE: return tr(lang, StrId::kReaderEncodingUtf16Le);
        case reader::TextEncoding::kUtf16BE: return tr(lang, StrId::kReaderEncodingUtf16Be);
        case reader::TextEncoding::kUtf8:
        default: return tr(lang, StrId::kReaderEncodingUtf8);
    }
}

inline const char* encodingPrefLabel(reader::EncodingPreference pref, services::i18n::Lang lang) {
    using services::i18n::StrId;
    using services::i18n::tr;
    switch (pref) {
        case reader::EncodingPreference::kUtf8: return tr(lang, StrId::kReaderEncodingUtf8);
        case reader::EncodingPreference::kUtf16LE: return tr(lang, StrId::kReaderEncodingUtf16Le);
        case reader::EncodingPreference::kUtf16BE: return tr(lang, StrId::kReaderEncodingUtf16Be);
        case reader::EncodingPreference::kAuto:
        default: return tr(lang, StrId::kReaderEncodingAuto);
    }
}

inline const char* layoutPresetLabel(uint8_t layoutVal, services::i18n::Lang lang) {
    using services::i18n::StrId;
    using services::i18n::tr;
    switch (static_cast<services::LayoutPreset>(layoutVal)) {
        case services::LayoutPreset::kCompact: return tr(lang, StrId::kSettingsLayoutCmp);
        case services::LayoutPreset::kComfort: return tr(lang, StrId::kSettingsLayoutCmf);
        case services::LayoutPreset::kLarge: return tr(lang, StrId::kSettingsLayoutLrg);
        case services::LayoutPreset::kStandard:
        default: return tr(lang, StrId::kSettingsLayoutStd);
    }
}

constexpr int16_t kNoChapter = -1;
constexpr int16_t kScanning = -2;

inline int16_t chapterAt(const reader::ChapterScanner& chapters, uint32_t offset) {
    if (chapters.isComplete() && !chapters.count()) return kNoChapter;
    if (offset < chapters.startOffset() || offset >= chapters.scannedThrough()) return kScanning;
    for (uint16_t i = chapters.count(); i > 0; --i) {
        if (chapters.entry(i - 1).byteOffset <= offset) return static_cast<int16_t>(i - 1);
    }
    return kNoChapter;
}

struct TocRows {
    bool showScanHere = false;
    bool showPrev = false;
    bool showNext = false;
    uint16_t chapterCount = 0u;

    uint16_t headerRows() const {
        return static_cast<uint16_t>((showScanHere ? 1u : 0u) + (showPrev ? 1u : 0u));
    }
    uint16_t totalRows() const {
        return static_cast<uint16_t>(headerRows() + chapterCount + (showNext ? 1u : 0u));
    }
    bool isScanHereRow(uint16_t row) const { return showScanHere && row == 0u; }
    bool isPrevRow(uint16_t row) const {
        return showPrev && row == static_cast<uint16_t>(showScanHere ? 1u : 0u);
    }
    bool isNextRow(uint16_t row) const {
        return showNext && row == static_cast<uint16_t>(headerRows() + chapterCount);
    }
    int32_t chapterIndexForRow(uint16_t row) const {
        const uint16_t hdr = headerRows();
        if (row < hdr || row >= hdr + chapterCount) return -1;
        return static_cast<int32_t>(row - hdr);
    }
};

inline TocRows buildTocRows(const reader::ChapterScanner& chapters, uint32_t docSize, uint32_t curOffset) {
    TocRows r{};
    r.chapterCount = chapters.count();
    r.showPrev = chapters.hasPrevWindow();
    r.showNext = chapters.hasMoreAfter(docSize);
    r.showScanHere = (curOffset < chapters.startOffset()) ||
                     (chapters.isComplete() && r.showNext && curOffset >= chapters.cursor());
    return r;
}

inline int16_t summaryHeight(core::Rect vp) { return vp.w < 200 ? 66 : (vp.w >= 360 ? 44 : 36); }

inline const gfx::IFontSource* readerFallbackSource(const gfx::FontRenderer& font) {
    const gfx::IFontSource* fallback = font.fallbackSource();
    return fallback ? fallback : font.primarySource();
}

inline gfx::FontRenderer readerChromeFont(const gfx::IFontSource* readingExt,
                                          const gfx::FontRenderer& uiFont,
                                          uint8_t targetPx = 12u) {
    const gfx::IFontSource* fallback = readerFallbackSource(uiFont);
    const gfx::IFontSource* uiPrimary = uiFont.primarySource();
    gfx::FontRenderer out(nullptr, nullptr);
    if (uiPrimary && uiPrimary != fallback && uiPrimary->pixelSize() == targetPx) {
        out.setChain(uiPrimary, (readingExt && readingExt != uiPrimary) ? readingExt : fallback);
    } else {
        out.setChain(readingExt ? readingExt : (uiPrimary ? uiPrimary : fallback), fallback);
    }
    out.setTargetPixelSize(targetPx);
    return out;
}

}  // namespace apps::reader_detail
