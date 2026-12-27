#pragma once

#include "emergency_font.h"
#include "rss.h"
#include "stream_rfnt_font.h"
#include "text_paginator.h"
#include "widgets.h"
#include <cstring>

namespace runtime {

// A page window, also used as network scratch while the list is hidden.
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
    services::RssConfig config;
    services::RssFeed feeds[services::RssConfig::kMaxFeeds];
    services::RssIndex index;
    services::RssUpdate update;
    RssWindow window;
    reader::PageLayout page;
    gfx::EmergencyFont emergency;
    vfs::VfsReadStream fontStream;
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
    bool fresh = false;
    bool articles = false;
    bool reading = false;
    char path[24];
    RssPhase phase = RssPhase::kIdle;
    RssPhase shownPhase = RssPhase::kIdle;
    uint32_t lastProgressMs = 0;
    uint16_t shownKb = 0;
};

}  // namespace runtime
