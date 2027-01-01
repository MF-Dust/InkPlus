#pragma once

#include "emergency_font.h"
#include "rss.h"
#include "stream_rfnt_font.h"
#include "text_paginator.h"
#include "widgets.h"
#include <cstring>

namespace runtime {

// A page window, also used as network scratch until an article is opened.
// Layout and drawing consume exactly the same bytes even after an Overlay.
struct RssWindow final : core::IReadStream {
    char bytes[1792];
    uint16_t length = 0;
    uint32_t size() const override { return length; }
    size_t readAt(uint32_t offset, uint8_t* dst, size_t n) const override {
        if (offset >= length) return 0;
        if (n > length - offset) n = length - offset;
        std::memcpy(dst, bytes + offset, n);
        return n;
    }
};

enum class RssPhase : uint8_t { kIdle, kRequested, kConnecting, kWaiting, kDownloading, kChecking,
                                kSuccess, kFailed };

struct RssWorkspace {
    ~RssWorkspace() {
        // RssUpdate cancels the writer in its destructor. Clear request data
        // for both boot and foreground downloads before the arena is reused.
        std::memset(config.key, 0, sizeof(config.key));
        std::memset(window.bytes, 0, sizeof(window.bytes));
        font.close();
        fontStream.close();
    }

    services::RssConfig config;
    services::RssFeed feeds[services::RssConfig::kMaxFeeds];
    services::RssIndex index;
    services::RssUpdate update;
    services::RssArticle article;
    uint8_t lastBank[services::RssConfig::kMaxFeeds]{};
    uint8_t fetchingBank = 0;  // Nonzero locks the selected row until cancel or publication.
    const char* requestedId() const { return fetchingBank ? index.id(list.selected() - 1) : nullptr; }
    RssWindow window;
    reader::PageLayout page;
    gfx::EmergencyFont emergency;
    vfs::FontReadStream fontStream;
    gfx::UiStreamRfntFont font;
    uikit::ListView list;
    static constexpr uint16_t kHistory = 256;
    uint16_t history[kHistory];
    uint16_t pageNo = 0;
    uint16_t firstPage = 0;
    uint16_t next = 0;
    uint8_t count = 0;
    uint8_t slot = 0;
    uint8_t fontPx = 0;
    uint8_t stepPx = 0;
    static_assert(services::RssConfig::kMaxFeeds <= 8);
    uint8_t attempted = 0;  // One automatic request per feed per visit.
    uint8_t failed = 0;
    bool offline = false;
    bool articles = false;
    bool reading = false;
    char path[24];
    RssPhase phase = RssPhase::kIdle;
    RssPhase shownPhase = RssPhase::kIdle;
    uint32_t lastProgressMs = 0;
    uint16_t shownKb = 0;
};

}  // namespace runtime
