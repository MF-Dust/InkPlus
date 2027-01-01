#include "files_screen.h"
#include "fhs_paths.h"
#include "file_browser.h"
#include "i18n_generated.h"
#include "icons.h"
#include "partition_table.h"
#include "record_store.h"
#include "system_bar.h"
#include "utf8.h"

#include <cstdio>
#include <cstring>

namespace apps {

namespace {

bool isSimpleMode(const services::Config* cfg) {
    return cfg && cfg->fileManagerMode == static_cast<uint8_t>(services::FileManagerMode::kSimple);
}

bool isUnderSdPath(const char* path) {
    uint8_t number = 0u;
    return path && vfs::parseSdPartitionPath(path, &number);
}

bool isJpeg(const char* path) {
    return vfs::hasExtensionIgnoreCase(path, ".jpg") || vfs::hasExtensionIgnoreCase(path, ".jpeg");
}

bool isImage(const core::VfsDirEntry& entry) {
    return !entry.isDir && (vfs::hasExtensionIgnoreCase(entry.name, ".bmp") || isJpeg(entry.name));
}

const uint8_t* fileIcon(const core::VfsDirEntry& entry, bool font, bool deleted) {
    if (entry.isDir) return gfx::icons::kFolder16;
    if (font) return gfx::icons::kType16;
    if (deleted) return gfx::icons::kTrash16;
    return isImage(entry) ? gfx::icons::kImage16 : gfx::icons::kBookOpen16;
}

void stopPreview(runtime::ScreenContext& ctx, runtime::FilesWorkspace& ws) {
    auto& task = ws.preview.task();
    ctx.tasks.cancelTask(&task);
    task.cancel();  // Also discard an already completed thumbnail.
    ws.previewStream.close();
}

struct RecentImageRecord {
    uint32_t version;
    char path[vfs::MountTable::kMaxPathLen];
    uint32_t checksum;

    uint32_t pathChecksum() const {
        return core::checksum32(reinterpret_cast<const uint8_t*>(this),
                                offsetof(RecentImageRecord, checksum));
    }

    bool load(vfs::VfsRecordStore& store) {
        return vfs::loadWithBackup(store, reinterpret_cast<uint8_t*>(this), sizeof(*this),
            [&](size_t length) {
                return length == sizeof(*this) && version == 1u &&
                       path[sizeof(path) - 1u] == '\0' && checksum == pathChecksum();
            });
    }
};

bool saveRecentImage(vfs::MountTable& fs, runtime::FilesWorkspace& ws) {
    if (ws.pendingImage == 0u) return true;
    ws.saveImageWhenIdle = false;
    const char* name = ws.entries[ws.pendingImage - 1u].name;
    const size_t dirLen = std::strlen(ws.currentDir);
    vfs::VfsRecordStore store(fs, vfs::kRecentImageStatePath);
    RecentImageRecord record;
    if (!record.load(store) || std::strncmp(record.path, ws.currentDir, dirLen) != 0 ||
        record.path[dirLen] != '/' || std::strcmp(record.path + dirLen + 1u, name) != 0) {
        record = {};
        if (!vfs::joinPath(ws.currentDir, name, record.path, sizeof(record.path))) return false;
        record.version = 1u;
        record.checksum = record.pathChecksum();
        if (!store.replace(reinterpret_cast<const uint8_t*>(&record), sizeof(record))) return false;
    }
    ws.pendingImage = 0u;
    return true;
}

void notifySaveFailed(runtime::ScreenContext& ctx) {
    using namespace services::i18n;
    ctx.commands.push(core::Command::toast(tr(langFromConfig(ctx.config.locale), StrId::kErrorSaveFailed)));
}

void formatCapacity(uint64_t freeBytes, uint64_t totalBytes, char* out, size_t cap) {
    constexpr uint64_t kMiB = 1024ull * 1024ull;
    constexpr uint64_t kGiB = 1024ull * kMiB;
    if (totalBytes >= kGiB) {
        const uint64_t freeTenths = (freeBytes * 10ull + kGiB / 2ull) / kGiB;
        const uint64_t totalTenths = (totalBytes * 10ull + kGiB / 2ull) / kGiB;
        INKSLIP_SNPRINTF_P(out, cap, INKSLIP_PSTR("%lu.%lu/%lu.%luG"),
                           static_cast<unsigned long>(freeTenths / 10ull),
                           static_cast<unsigned long>(freeTenths % 10ull),
                           static_cast<unsigned long>(totalTenths / 10ull),
                           static_cast<unsigned long>(totalTenths % 10ull));
    } else {
        const unsigned long freeM = static_cast<unsigned long>((freeBytes + 524288u) / (1024u * 1024u));
        const unsigned long totalM = static_cast<unsigned long>((totalBytes + 524288u) / (1024u * 1024u));
        INKSLIP_SNPRINTF_P(out, cap, INKSLIP_PSTR("%lu/%luM"), freeM, totalM);
    }
}

const char* formatDisplayName(const char* raw, char* buf, size_t cap) {
    if (!raw || !raw[0]) return "";
    if constexpr (!vfs::kLegacyFatNames) return raw;
    const size_t len = std::strlen(raw);
    if (gfx::isValidUtf8(raw, len)) return raw;
    if (vfs::decodeGb2312ToUtf8(raw, len, buf, cap)) return buf;
    return raw;
}

}  // namespace

// Keep the permanent screen in .bss instead of storing its buffers in the image.
FilesScreen::FilesScreen() = default;

const char* FilesScreen::barTitle() const {
    auto* ws = workspace();
    if (ws && ws->previewActive() && list_.selected() < ws->count)
        return ws->entries[list_.selected()].name;
    const auto lang = services::i18n::langFromConfig(cfg_ ? cfg_->locale : 0u);
    const char* title = nullptr;
    if (simpleView_ == kSimpleRoot) {
        title = services::i18n::tr(lang, services::i18n::StrId::kFilesTitle);
    } else if (simpleView_ == kSimpleInternal) {
        title = services::i18n::tr(lang, services::i18n::StrId::kFilesInternalStorage);
    } else if (simpleView_ == kSimpleDir && savedDir_[0] != '\0') {
        if (std::strcmp(savedDir_, vfs::kBooksDir) == 0) {
            title = services::i18n::tr(lang, services::i18n::StrId::kFilesBooksDir);
        } else if (std::strcmp(savedDir_, vfs::kFontsDir) == 0) {
            title = services::i18n::tr(lang, services::i18n::StrId::kFilesFontsDir);
        } else if (vfs::isSdPartitionRoot(savedDir_)) {
            uint8_t num = 0u;
            (void)vfs::parseSdPartitionPath(savedDir_, &num);
            core::PartitionInfo info{};
            if (ws && findSimplePartition(num, info)) {
                char base[32]{};
                std::snprintf(base, sizeof(base),
                              services::i18n::tr(lang, services::i18n::StrId::kFilesSdPartitionFmt),
                              static_cast<unsigned>(num));
                if (info.state == core::PartitionState::kMounted && info.label[0] != '\0') {
                    char combined[64]{};
                    INKSLIP_SNPRINTF_P(combined, sizeof(combined), INKSLIP_PSTR("%s - %s"), base, info.label);
                    gfx::copyUtf8Truncated(ws->storageText, sizeof(ws->storageText), combined);
                } else {
                    gfx::copyUtf8Truncated(ws->storageText, sizeof(ws->storageText), base);
                }
                return ws->storageText;
            }
        } else {
            const char* base = vfs::baseName(savedDir_);
            title = ws ? formatDisplayName(base, ws->storageText, sizeof(ws->storageText)) : base;
        }
    }
    if (title && title[0] != '\0') return title;
    if (savedDir_[0] != '\0' && std::strcmp(savedDir_, "/") != 0) {
        return ws ? formatDisplayName(savedDir_, ws->storageText, sizeof(ws->storageText)) : savedDir_;
    }
    return services::i18n::tr(lang, services::i18n::StrId::kFilesTitle);
}

void FilesScreen::formatBarTitle(char* out, size_t cap) const {
    if (!out || cap == 0u) return;
    const char* title = barTitle();
    if (!title) {
        out[0] = '\0';
        return;
    }
    const size_t len = std::strlen(title);
    if (len >= cap && cap > 4u) {
        const char* slash = std::strrchr(title, '/');
        if (slash && slash > title && slash[1] != '\0') {
            std::memcpy(out, ".../", 4u);
            gfx::copyUtf8Truncated(out + 4, cap - 4u, slash + 1);
            return;
        }
    }
    gfx::copyUtf8Truncated(out, cap, title);
}

runtime::FilesWorkspace* FilesScreen::workspace() const {
    return arenaRef_ ? arenaRef_->resolve(wsHandle_) : nullptr;
}

bool FilesScreen::findSimplePartition(uint8_t number, core::PartitionInfo& out) const {
    if (!sd_) return false;
    const uint8_t count = sd_->partitionCount();
    for (uint8_t i = 0u; i < count; ++i) {
        core::PartitionInfo info{};
        if (sd_->partitionAt(i, info) && info.number == number) {
            out = info;
            return true;
        }
    }
    return false;
}

const char* FilesScreen::partitionStateText(core::PartitionState state,
                                            services::i18n::Lang lang) const {
    using services::i18n::StrId;
    switch (state) {
        case core::PartitionState::kUnsupportedFs:
            return services::i18n::tr(lang, StrId::kFilesSdUnsupportedFs);
        case core::PartitionState::kLimitExceeded:
            return services::i18n::tr(lang, StrId::kFilesSdLimitExceeded);
        case core::PartitionState::kMountFailed:
        default:
            return services::i18n::tr(lang, StrId::kFilesSdMountFailed);
    }
}

void FilesScreen::releaseWorkspace(runtime::ScreenContext& ctx) {
    if (runtime::FilesWorkspace* ws = workspace()) {
        stopPreview(ctx, *ws);
        if (std::strlen(ws->currentDir) < sizeof(savedDir_)) {
            std::snprintf(savedDir_, sizeof(savedDir_), "%.127s", ws->currentDir);
        } else {
            std::snprintf(savedDir_, sizeof(savedDir_), "/");
        }
        savedSelected_ = list_.selected();
    }
    (void)ctx.arena.release(wsHandle_);
    arenaRef_ = nullptr;
}

void FilesScreen::onEnter(runtime::ScreenContext& ctx) {
    cfg_ = &ctx.config;
    sd_ = ctx.sdStorage;
    if (ctx.sdStorage) ctx.sdStorage->refresh();
    arenaRef_ = &ctx.arena;
    (void)ctx.arena.acquireFiles(core::AppId::kFiles, &wsHandle_);
    lastViewport_ = ctx.compositor.viewport();
    if (isSimpleMode(cfg_)) {
        simpleView_ = kSimpleRoot;
        reloadSimpleRoot(ctx);
        list_.setSelected(0u);
    } else {
        simpleView_ = kSimpleNone;
        reloadDir(ctx, savedDir_[0] ? savedDir_ : "/");
        list_.setSelected(0u);
    }
    savedSelected_ = 0u;
}

void FilesScreen::onSuspend(runtime::ScreenContext& ctx) {
    releaseWorkspace(ctx);
}

void FilesScreen::onResume(runtime::ScreenContext& ctx) {
    cfg_ = &ctx.config;
    sd_ = ctx.sdStorage;
    const bool internal = isSimpleMode(cfg_) && simpleView_ == kSimpleInternal;
    if (sd_ && !internal && (!savedDir_[0] || std::strcmp(savedDir_, "/") == 0 ||
                            isUnderSdPath(savedDir_))) {
        sd_->refresh();
    }
    arenaRef_ = &ctx.arena;
    (void)ctx.arena.acquireFiles(core::AppId::kFiles, &wsHandle_);
    lastViewport_ = ctx.compositor.viewport();
    if (isSimpleMode(cfg_)) {
        if (simpleView_ == kSimpleInternal) {
            reloadSimpleInternal(ctx);
        } else if (simpleView_ == kSimpleDir) {
            reloadDir(ctx, savedDir_[0] ? savedDir_ : "/");
        } else {
            simpleView_ = kSimpleRoot;
            reloadSimpleRoot(ctx);
        }
    } else {
        simpleView_ = kSimpleNone;
        reloadDir(ctx, savedDir_[0] ? savedDir_ : "/");
    }
    if (savedSelected_ < list_.count()) list_.setSelected(savedSelected_);
}

void FilesScreen::onExit(runtime::ScreenContext& ctx) {
    releaseWorkspace(ctx);
    savedDir_[0] = '\0';
    savedSelected_ = 0u;
    simpleView_ = kSimpleNone;
}

bool FilesScreen::persistBeforeModeChange(runtime::ScreenContext& ctx) {
    auto* ws = workspace();
    return !ws || saveRecentImage(ctx.vfs, *ws);
}

void FilesScreen::reloadDir(runtime::ScreenContext& ctx, const char* dir) {
    runtime::FilesWorkspace* ws = workspace();
    if (!ws) return;
    char norm[vfs::MountTable::kMaxPathLen];
    if (!vfs::normalizePath(dir, norm, sizeof(norm))) {
        std::snprintf(norm, sizeof(norm), "/");
    }
    std::snprintf(ws->currentDir, sizeof(ws->currentDir), "%s", norm);
    if (std::strlen(norm) < sizeof(savedDir_)) {
        std::snprintf(savedDir_, sizeof(savedDir_), "%.127s", norm);
    } else {
        std::snprintf(savedDir_, sizeof(savedDir_), "/");
    }
    vfs::FileBrowser browser(ctx.vfs, ctx.sdStorage);
    ws->count = browser.list(ws->currentDir, ws->entries, runtime::FilesWorkspace::kMaxEntries,
                             nullptr, ctx.config.showSystemFilesEnabled);
    if (isSimpleMode(cfg_)) simpleView_ = kSimpleDir;
    syncList(ctx.compositor.viewport());
    list_.setSelected(0u);
    ctx.compositor.invalidate(ctx.compositor.contentRect());
}

void FilesScreen::reloadSimpleRoot(runtime::ScreenContext& ctx) {
    runtime::FilesWorkspace* ws = workspace();
    if (!ws) return;
    const auto lang = services::i18n::langFromConfig(ctx.config.locale);
    using services::i18n::StrId;
    using services::i18n::tr;
    simpleView_ = kSimpleRoot;
    std::snprintf(ws->currentDir, sizeof(ws->currentDir), "/");
    ws->entries[0] = {};
    std::snprintf(ws->entries[0].name, sizeof(ws->entries[0].name), "%s",
                  tr(lang, StrId::kFilesInternalStorage));
    ws->entries[0].isDir = true;
    simpleRootNumbers_[0] = 0u;
    ws->count = 1u;

    // LittleFS may traverse the filesystem for used space. Sample on root
    // entry/resume, alongside SD statistics, never on a focus or Toast repaint.
    ws->storageText[0] = '\0';
    const auto stats = ctx.vfs.storageStats("/");
    if (stats.mounted && stats.totalBytes >= stats.usedBytes) {
        formatCapacity(stats.totalBytes - stats.usedBytes, stats.totalBytes,
                       ws->storageText, sizeof(ws->storageText));
    }

    if (sd_ && sd_->ensureLoaded()) {
        sd_->refreshStorageStats();
        struct RootPart {
            uint32_t lba;
            uint8_t number;
            bool mounted;
            char label[sizeof(core::PartitionInfo::label)];
        };
        RootPart parts[vfs::kMaxSdPartitions]{};
        static_assert(sizeof(parts) <= 256u);
        static_assert(sizeof(simpleRootNumbers_) >= 1u + vfs::kMaxSdPartitions);
        uint8_t partCount = 0u;
        const uint8_t total = sd_->partitionCount();
        const uint8_t limit = total > vfs::kMaxSdPartitions ? vfs::kMaxSdPartitions : total;
        for (uint8_t i = 0u; i < limit; ++i) {
            core::PartitionInfo info{};
            if (!sd_->partitionAt(i, info)) continue;
            auto& part = parts[partCount++];
            part.number = info.number;
            part.lba = info.startLba;
            part.mounted = info.state == core::PartitionState::kMounted;
            std::memcpy(part.label, info.label, sizeof(part.label) - 1u);
        }
        for (uint8_t i = 1u; i < partCount; ++i) {
            RootPart key = parts[i];
            uint8_t j = i;
            while (j > 0u && (key.lba < parts[j - 1u].lba ||
                              (key.lba == parts[j - 1u].lba && key.number < parts[j - 1u].number))) {
                parts[j] = parts[j - 1u];
                --j;
            }
            parts[j] = key;
        }
        for (uint8_t i = 0u; i < partCount; ++i) {
            const size_t row = ws->count++;
            ws->entries[row] = {};
            char base[32]{};
            std::snprintf(base, sizeof(base), tr(lang, StrId::kFilesSdPartitionFmt),
                          static_cast<unsigned>(parts[i].number));
            if (parts[i].mounted && parts[i].label[0] != '\0') {
                std::snprintf(ws->entries[row].name, sizeof(ws->entries[row].name),
                              "%s - %s", base, parts[i].label);
            } else {
                std::snprintf(ws->entries[row].name, sizeof(ws->entries[row].name), "%s", base);
            }
            ws->entries[row].isDir = parts[i].mounted;
            simpleRootNumbers_[row] = parts[i].number;
        }
        if (total > vfs::kMaxSdPartitions) {
            (void)ctx.commands.push(core::Command::toast(tr(lang, StrId::kFilesSdIgnoredExtra)));
        }
    } else if (sd_ && sd_->tableState() == core::SdTableState::kUnsupported) {
        (void)ctx.commands.push(core::Command::toast(tr(lang, StrId::kFilesSdTableUnsupported)));
    }
    syncList(ctx.compositor.viewport());
    ctx.compositor.invalidate(ctx.compositor.contentRect());
}

void FilesScreen::reloadSimpleInternal(runtime::ScreenContext& ctx) {
    runtime::FilesWorkspace* ws = workspace();
    if (!ws) return;
    const auto lang = services::i18n::langFromConfig(ctx.config.locale);
    using services::i18n::StrId;
    using services::i18n::tr;
    simpleView_ = kSimpleInternal;
    std::snprintf(ws->currentDir, sizeof(ws->currentDir), "/");
    ws->count = 2u;
    ws->entries[0] = {};
    ws->entries[1] = {};
    std::snprintf(ws->entries[0].name, sizeof(ws->entries[0].name), "%s",
                  tr(lang, StrId::kFilesBooksDir));
    std::snprintf(ws->entries[1].name, sizeof(ws->entries[1].name), "%s",
                  tr(lang, StrId::kFilesFontsDir));
    ws->entries[0].isDir = true;
    ws->entries[1].isDir = true;
    syncList(ctx.compositor.viewport());
    list_.setSelected(0u);
    ctx.compositor.invalidate(ctx.compositor.contentRect());
}

void FilesScreen::resetToRoot(runtime::ScreenContext& ctx) {
    if (isSimpleMode(cfg_)) {
        reloadSimpleRoot(ctx);
    } else {
        simpleView_ = kSimpleNone;
        reloadDir(ctx, "/");
    }
    list_.setSelected(0u);
}

void FilesScreen::syncList(core::Rect viewport) {
    runtime::FilesWorkspace* ws = workspace();
    lastViewport_ = viewport;
    const int16_t top = compositor::SystemBar::heightFor(viewport);
    const int16_t rowH = uikit::ListView::spaciousRowHeightFor(viewport);
    const core::Rect area{viewport.x, static_cast<int16_t>(viewport.y + top),
                          viewport.w, static_cast<int16_t>(viewport.h - top)};
    // The last two rows at either root are navigation entries.
    const bool root = ws && (simpleView_ == kSimpleRoot ||
                            (simpleView_ == kSimpleNone && std::strcmp(ws->currentDir, "/") == 0));
    list_.configure(area, ws ? static_cast<uint16_t>(ws->count + (root ? 2u : 0u)) : 0u, rowH);
}

bool FilesScreen::buildSelectedPath(char* out, size_t cap) const {
    const runtime::FilesWorkspace* ws = workspace();
    if (!ws || ws->count == 0u || list_.selected() >= ws->count) return false;
    if (simpleView_ == kSimpleRoot || simpleView_ == kSimpleInternal) return false;
    return vfs::joinPath(ws->currentDir, ws->entries[list_.selected()].name, out, cap);
}

bool FilesScreen::guardStorageDuringAction(runtime::ScreenContext& ctx) {
    runtime::FilesWorkspace* ws = workspace();
    if (!ws) return false;
    uint8_t number = 0u;
    if (!vfs::parseSdPartitionPath(ws->currentDir, &number)) return true;
    bool mounted = false;
    if (ctx.sdStorage) {
        if (ctx.sdStorage->tableState() != core::SdTableState::kNoCard) ctx.sdStorage->refresh();
        core::PartitionInfo info{};
        mounted = findSimplePartition(number, info) &&
                  info.state == core::PartitionState::kMounted &&
                  ctx.vfs.isMounted(info.path);
    } else {
        char prefix[32]{};
        mounted = vfs::formatSdPartitionPath(number, prefix, sizeof(prefix)) &&
                  ctx.vfs.isMounted(prefix);
    }
    if (mounted) return true;
    closePreview(ctx, *ws);
    const auto lang = services::i18n::langFromConfig(ctx.config.locale);
    (void)ctx.commands.push(core::Command::toast(
        services::i18n::tr(lang, services::i18n::StrId::kFilesSdRemoved)));
    resetToRoot(ctx);
    return false;
}

void FilesScreen::openFileActionSheet(runtime::ScreenContext& ctx) {
    runtime::FilesWorkspace* ws = workspace();
    if (!ws || ws->count == 0u || list_.selected() >= ws->count) return;
    const auto& ent = ws->entries[list_.selected()];
    if (ent.isDir) return;

    const auto lang = services::i18n::langFromConfig(ctx.config.locale);
    using services::i18n::StrId;
    using services::i18n::tr;

    char fullPath[vfs::MountTable::kMaxPathLen];
    if (!buildSelectedPath(fullPath, sizeof(fullPath))) return;

    const bool isFont = vfs::hasExtensionIgnoreCase(ent.name, ".rfnt");
    const bool isDeleted = vfs::hasExtensionIgnoreCase(ent.name, ".del");
    const bool isActiveBook = !isFont && !isDeleted && !isImage(ent) &&
                              ctx.config.lastBookPath[0] != '\0' &&
                              std::strcmp(ctx.config.lastBookPath, fullPath) == 0;
    const bool isActiveReadingFont = isFont &&
                                     ctx.config.readingFontPath[0] != '\0' &&
                                     std::strcmp(ctx.config.readingFontPath, fullPath) == 0;
    const bool isActiveUiFont = isFont &&
                                ctx.config.uiFontPath[0] != '\0' &&
                                std::strcmp(ctx.config.uiFontPath, fullPath) == 0;

    const uint8_t* titleIcon = fileIcon(ent, isFont, isDeleted);
    const char* items[4]{};
    const uint8_t* icons[4]{};
    const char* hints[4]{};
    uint8_t itemCount = 3u;

    if (isFont) {
        items[0] = tr(lang, StrId::kFilesUseFont);
        icons[0] = gfx::icons::kType16;
        hints[0] = isActiveReadingFont ? tr(lang, StrId::kFilesTagActive) : nullptr;
        items[1] = tr(lang, StrId::kFilesUseUiFont);
        icons[1] = gfx::icons::kType16;
        hints[1] = isActiveUiFont ? tr(lang, StrId::kFilesTagActive) : nullptr;
        items[2] = tr(lang, StrId::kFilesDelete);
        icons[2] = gfx::icons::kTrash16;
        hints[2] = nullptr;
        items[3] = tr(lang, StrId::kCommonCancel);
        icons[3] = gfx::icons::kParent16;
        hints[3] = nullptr;
        itemCount = 4u;
    } else if (isDeleted) {
        items[0] = tr(lang, StrId::kFilesRestore);
        icons[0] = gfx::icons::kRotateCcw16;
        hints[0] = nullptr;
    } else {
        items[0] = tr(lang, StrId::kFilesOpen);
        icons[0] = titleIcon;
        hints[0] = isActiveBook ? tr(lang, StrId::kFilesTagReading) : nullptr;
    }
    if (!isFont) {
        items[1] = tr(lang, StrId::kFilesDelete);
        icons[1] = gfx::icons::kTrash16;
        hints[1] = nullptr;
        items[2] = tr(lang, StrId::kCommonCancel);
        icons[2] = gfx::icons::kParent16;
        hints[2] = nullptr;
    }

    char titleBuf[64]{};
    const char* sheetTitle = formatDisplayName(ent.name, titleBuf, sizeof(titleBuf));
    auto* sheet = ctx.overlaySlot.emplace<uikit::ActionSheet>(
        kDlgActions, sheetTitle, items, itemCount, 0u, titleIcon, icons, hints, true);
    ctx.compositor.setOverlay(sheet);
}

void FilesScreen::openRecentImage(runtime::ScreenContext& ctx, runtime::FilesWorkspace& ws) {
    using namespace services::i18n;
    const auto lang = langFromConfig(ctx.config.locale);
    vfs::VfsRecordStore store(ctx.vfs, vfs::kRecentImageStatePath);
    RecentImageRecord record;
    if (!record.load(store)) {
        ctx.commands.push(core::Command::toast(tr(lang, StrId::kFilesNoRecentImage)));
        return;
    }
    char dir[vfs::MountTable::kMaxPathLen];
    if (vfs::normalizePath(record.path, dir, sizeof(dir)) && std::strcmp(record.path, dir) == 0 &&
        vfs::isUserVisiblePath(dir) && vfs::parentDir(record.path, dir, sizeof(dir))) {
        if (ctx.sdStorage && isUnderSdPath(dir)) ctx.sdStorage->refresh();
        reloadDir(ctx, dir);
        const char* name = vfs::baseName(record.path);
        for (uint16_t i = 0u; i < ws.count; ++i) {
            if (isImage(ws.entries[i]) && std::strcmp(ws.entries[i].name, name) == 0) {
                list_.setSelected(i);
                openPreview(ctx, ws, record.path);
                return;
            }
        }
        resetToRoot(ctx);
        list_.setSelected(list_.count() - 2u);
    }
    ctx.commands.push(core::Command::toast(tr(lang, StrId::kFilesOpenFailed)));
}

void FilesScreen::closePreview(runtime::ScreenContext& ctx, runtime::FilesWorkspace& ws) {
    stopPreview(ctx, ws);
    if (!saveRecentImage(ctx.vfs, ws)) {
        // Leaving the preview lets the user recover space and reopen the image.
        ws.pendingImage = 0u;
        notifySaveFailed(ctx);
    }
}

void FilesScreen::openPreview(runtime::ScreenContext& ctx, runtime::FilesWorkspace& ws, const char* path) {
    stopPreview(ctx, ws);
    if (!path || !vfs::isUserVisiblePath(path) || !ws.previewStream.open(ctx.vfs, path)) {
        previewFailed(ctx, ws);
        return;
    }
    const core::Rect area = ctx.compositor.contentRect();
    const auto status = isJpeg(path) ? ws.preview.beginJpeg(ws.previewStream, area)
                                     : ws.preview.beginBmp(ws.previewStream, area);
    if (!status.ok() || !ctx.tasks.schedule(&ws.preview.task(), ctx.screenGeneration)) {
        previewFailed(ctx, ws);
        return;
    }
    ctx.compositor.invalidate(area);
}

void FilesScreen::previewFailed(runtime::ScreenContext& ctx, runtime::FilesWorkspace& ws) {
    closePreview(ctx, ws);
    ctx.compositor.invalidate(ctx.compositor.contentRect());
    if (guardStorageDuringAction(ctx)) {
        const auto lang = services::i18n::langFromConfig(ctx.config.locale);
        ctx.commands.push(core::Command::toast(services::i18n::tr(lang, services::i18n::StrId::kFilesOpenFailed)));
    }
}

void FilesScreen::onPreviewEvent(const core::Event& ev, runtime::ScreenContext& ctx, runtime::FilesWorkspace& ws) {
    if (ev.type == core::EventType::kTick) {
        if (ws.previewStream.isOpen() && ws.preview.task().isDone()) {
            if (!ws.preview.ready()) {
                previewFailed(ctx, ws);
                return;
            }
            ws.pendingImage = static_cast<uint8_t>(list_.selected() + 1u);
            ws.imageCompletedMs = ctx.state.nowMs;
            ws.saveImageWhenIdle = true;
            ctx.compositor.invalidate(ctx.compositor.contentRect());
            ws.previewStream.close();
        }
        if (!ws.previewStream.isOpen() && ws.saveImageWhenIdle &&
            ctx.state.nowMs - ws.imageCompletedMs >= 2000u && !saveRecentImage(ctx.vfs, ws)) {
            notifySaveFailed(ctx);
        }
        return;
    }
    if (ev.type != core::EventType::kAction || !guardStorageDuringAction(ctx)) return;
    const auto action = ev.data.action;
    if (action == core::Action::kBack || action == core::Action::kConfirm) {
        closePreview(ctx, ws);
        ctx.compositor.invalidate(ctx.compositor.contentRect());
        return;
    }
    if (action != core::Action::kPrev && action != core::Action::kNext) return;
    // Traverse only the current directory slice. A single image stays put.
    size_t index = list_.selected();
    for (size_t i = 1; i < ws.count; ++i) {
        index = (index + (action == core::Action::kNext ? 1u : ws.count - 1u)) % ws.count;
        if (!isImage(ws.entries[index])) continue;
        list_.setSelected(static_cast<uint16_t>(index));
        char path[vfs::MountTable::kMaxPathLen];
        openPreview(ctx, ws, buildSelectedPath(path, sizeof(path)) ? path : nullptr);
        return;
    }
    const auto lang = services::i18n::langFromConfig(ctx.config.locale);
    ctx.commands.push(core::Command::toast(services::i18n::tr(lang, services::i18n::StrId::kFilesSingleImage)));
}

void FilesScreen::onEvent(const core::Event& ev, runtime::ScreenContext& ctx) {
    cfg_ = &ctx.config;
    sd_ = ctx.sdStorage;
    const auto lang = services::i18n::langFromConfig(ctx.config.locale);
    using services::i18n::StrId;
    using services::i18n::tr;
    runtime::FilesWorkspace* ws = workspace();
    if (!ws) return;
    if (ws->previewActive()) {
        onPreviewEvent(ev, ctx, *ws);
        return;
    }

    if (ev.type == core::EventType::kDialogResult) {
        if (!ev.data.dialog.accepted) return;
        if (!guardStorageDuringAction(ctx)) return;
        char fullPath[vfs::MountTable::kMaxPathLen];
        if (!buildSelectedPath(fullPath, sizeof(fullPath))) return;

        if (ev.data.dialog.requestId == kDlgActions) {
            const int16_t value = ev.data.dialog.value;
            if (vfs::hasExtensionIgnoreCase(fullPath, ".rfnt")) {
                if (value == 0) {
                    std::snprintf(ctx.config.readingFontPath, sizeof(ctx.config.readingFontPath), "%.95s", fullPath);
                    ctx.commands.push(core::Command::simple(core::CommandType::kSaveConfig));
                    ctx.commands.push(core::Command::toast(tr(lang, StrId::kFilesFontActivated)));
                    ctx.compositor.invalidate(ctx.compositor.contentRect());
                } else if (value == 1) {
                    std::snprintf(ctx.config.uiFontPath, sizeof(ctx.config.uiFontPath), "%.95s", fullPath);
                    ctx.commands.push(core::Command::simple(core::CommandType::kSaveConfig));
                    ctx.commands.push(core::Command::toast(tr(lang, StrId::kFilesUiFontActivated)));
                    ctx.compositor.invalidate(ctx.compositor.contentRect());
                } else if (value == 2) {
                    auto* dlg = ctx.overlaySlot.emplace<uikit::ConfirmDialog>(
                        kDlgDeleteConfirm, tr(lang, StrId::kFilesDeleteTitle), tr(lang, StrId::kFilesDeleteMsg),
                        tr(lang, StrId::kCommonCancel), tr(lang, StrId::kFilesDelete), false,
                        gfx::icons::kTrash16);
                    ctx.compositor.setOverlay(dlg);
                }
            } else if (value == 0) {
                const auto& ent = ws->entries[list_.selected()];
                if (ent.isDir) {
                    reloadDir(ctx, fullPath);
                } else if (isImage(ent)) {
                    openPreview(ctx, *ws, fullPath);
                } else if (vfs::hasExtensionIgnoreCase(fullPath, ".del")) {
                    const size_t len = std::strlen(fullPath);
                    if (len > 4u) {
                        char restored[vfs::MountTable::kMaxPathLen];
                        std::snprintf(restored, sizeof(restored), "%.*s",
                                      static_cast<int>(len - 4u), fullPath);
                        vfs::FileBrowser browser(ctx.vfs, ctx.sdStorage);
                        if (browser.rename(fullPath, restored)) {
                            reloadDir(ctx, ws->currentDir);
                        } else {
                            ctx.commands.push(core::Command::toast(tr(lang, StrId::kErrorSaveFailed)));
                        }
                    }
                } else {
                    ctx.commands.push(core::Command::openBook(fullPath));
                }
            } else if (value == 1) {
                auto* dlg = ctx.overlaySlot.emplace<uikit::ConfirmDialog>(
                    kDlgDeleteConfirm, tr(lang, StrId::kFilesDeleteTitle), tr(lang, StrId::kFilesDeleteMsg),
                    tr(lang, StrId::kCommonCancel), tr(lang, StrId::kFilesDelete), false,
                    gfx::icons::kTrash16);
                ctx.compositor.setOverlay(dlg);
            }
        } else if (ev.data.dialog.requestId == kDlgDeleteConfirm) {
            vfs::FileBrowser browser(ctx.vfs, ctx.sdStorage);
            if (browser.remove(fullPath)) {
                ctx.commands.push(core::Command::toast(tr(lang, StrId::kFilesDeleted)));
                reloadDir(ctx, ws->currentDir);
            } else {
                ctx.commands.push(core::Command::toast(tr(lang, StrId::kErrorDeleteFailed)));
            }
        }
        return;
    }

    if (ev.type != core::EventType::kAction) return;
    const auto action = ev.data.action;
    // Opening an action sheet uses cached entries. Check the card once when
    // the user accepts the dialog, or now if navigating to another directory.
    if (action == core::Action::kBack ||
        (action == core::Action::kConfirm && list_.selected() < ws->count &&
         ws->entries[list_.selected()].isDir)) {
        if (!guardStorageDuringAction(ctx)) return;
        ws = workspace();
        if (!ws) return;
    }
    switch (action) {
        case core::Action::kPrev: {
            const auto d = list_.moveFocus(-1);
            if (d.changed) ctx.compositor.invalidate(d.damage);
            break;
        }
        case core::Action::kNext: {
            const auto d = list_.moveFocus(1);
            if (d.changed) ctx.compositor.invalidate(d.damage);
            break;
        }
        case core::Action::kConfirm: {
            const uint16_t selected = list_.selected();
            if (selected >= list_.count()) break;
            if (selected == ws->count) {
                openRecentImage(ctx, *ws);
                break;
            }
            if (selected > ws->count) {
                ctx.commands.push(core::Command::pushApp(core::AppId::kRss));
                break;
            }
            if (simpleView_ == kSimpleRoot) {
                if (simpleRootNumbers_[selected] == 0u) {
                    reloadSimpleInternal(ctx);
                    break;
                }
                if (sd_) sd_->refresh();
                core::PartitionInfo info{};
                if (!findSimplePartition(simpleRootNumbers_[selected], info)) {
                    ctx.commands.push(core::Command::toast(tr(lang, StrId::kFilesSdRemoved)));
                    reloadSimpleRoot(ctx);
                    list_.setSelected(0u);
                    break;
                }
                if (info.state != core::PartitionState::kMounted || !ctx.vfs.isMounted(info.path)) {
                    ctx.commands.push(core::Command::toast(partitionStateText(info.state, lang)));
                    break;
                }
                reloadDir(ctx, info.path);
                break;
            }
            if (simpleView_ == kSimpleInternal) {
                reloadDir(ctx, selected == 0u ? vfs::kBooksDir : vfs::kFontsDir);
                break;
            }
            char fullPath[vfs::MountTable::kMaxPathLen];
            if (!buildSelectedPath(fullPath, sizeof(fullPath))) return;
            const auto& ent = ws->entries[list_.selected()];
            if (ent.isDir) {
                if (simpleView_ == kSimpleNone && std::strcmp(ws->currentDir, "/") == 0 &&
                    ctx.sdStorage && std::strncmp(ent.name, "mnt/", 4) == 0) {
                    ctx.sdStorage->refresh();
                    if (!ctx.vfs.isMounted(fullPath)) {
                        ctx.commands.push(core::Command::toast(tr(lang, StrId::kFilesSdRemoved)));
                        reloadDir(ctx, "/");
                        break;
                    }
                }
                reloadDir(ctx, fullPath);
            } else {
                // Dual-key friendly file ActionSheet (Open / Delete / Restore / Use Font, ADR-0022).
                openFileActionSheet(ctx);
            }
            break;
        }
        case core::Action::kQuick: {
            if (simpleView_ == kSimpleNone || simpleView_ == kSimpleDir) {
                if (ws->count > 0u && std::strcmp(ws->currentDir, "/") != 0) {
                    openFileActionSheet(ctx);
                }
            }
            break;
        }
        case core::Action::kBack: {
            if (simpleView_ == kSimpleRoot) {
                ctx.commands.push(core::Command::simple(core::CommandType::kPopScreen));
                break;
            }
            if (simpleView_ == kSimpleInternal) {
                reloadSimpleRoot(ctx);
                list_.setSelected(0u);
                break;
            }
            if (simpleView_ == kSimpleDir) {
                if (vfs::isSdPartitionRoot(ws->currentDir)) {
                    uint8_t num = 0u;
                    (void)vfs::parseSdPartitionPath(ws->currentDir, &num);
                    reloadSimpleRoot(ctx);
                    for (uint16_t i = 0u; i < ws->count; ++i) {
                        if (simpleRootNumbers_[i] == num) {
                            list_.setSelected(i);
                            break;
                        }
                    }
                    break;
                }
                if (std::strcmp(ws->currentDir, vfs::kBooksDir) == 0 ||
                    std::strcmp(ws->currentDir, vfs::kFontsDir) == 0) {
                    const bool books = std::strcmp(ws->currentDir, vfs::kBooksDir) == 0;
                    reloadSimpleInternal(ctx);
                    list_.setSelected(books ? 0u : 1u);
                    break;
                }
                char parent[vfs::MountTable::kMaxPathLen];
                if (vfs::parentDir(ws->currentDir, parent, sizeof(parent))) {
                    const char* exitedName = vfs::baseName(ws->currentDir);
                    reloadDir(ctx, parent);
                    for (uint16_t i = 0u; i < ws->count; ++i) {
                        if (ws->entries[i].isDir && std::strcmp(ws->entries[i].name, exitedName) == 0) {
                            list_.setSelected(i);
                            break;
                        }
                    }
                }
                break;
            }
            if (std::strcmp(ws->currentDir, "/") == 0) {
                ctx.commands.push(core::Command::simple(core::CommandType::kPopScreen));
            } else {
                char exitedName[64]{};
                if (vfs::isSdPartitionRoot(ws->currentDir)) {
                    std::snprintf(exitedName, sizeof(exitedName), "%s", ws->currentDir + 1u);
                } else {
                    std::snprintf(exitedName, sizeof(exitedName), "%.63s", vfs::baseName(ws->currentDir));
                }
                char parent[vfs::MountTable::kMaxPathLen];
                if (vfs::parentDir(ws->currentDir, parent, sizeof(parent))) {
                    if (std::strcmp(parent, "/mnt") == 0) std::snprintf(parent, sizeof(parent), "/");
                    reloadDir(ctx, parent);
                    if (exitedName[0]) {
                        for (uint16_t i = 0; i < ws->count; ++i) {
                            if (ws->entries[i].isDir && std::strcmp(ws->entries[i].name, exitedName) == 0) {
                                list_.setSelected(i);
                                break;
                            }
                        }
                    }
                }
            }
            break;
        }
        default:
            break;
    }
}

void FilesScreen::render(gfx::Canvas& canvas, const gfx::FontRenderer& font,
                         core::Rect viewport, core::Rect damage) {
    if (viewport != lastViewport_) syncList(viewport);
    const runtime::FilesWorkspace* ws = workspace();
    const auto lang = services::i18n::langFromConfig(cfg_ ? cfg_->locale : 0u);
    using services::i18n::StrId;
    using services::i18n::tr;

    const int16_t top = compositor::SystemBar::heightFor(viewport);
    const core::Rect content{viewport.x, static_cast<int16_t>(viewport.y + top),
                             viewport.w, static_cast<int16_t>(viewport.h - top)};
    if (ws && ws->previewActive()) {
        if (!content.intersects(damage)) return;
        if (ws->preview.ready()) {
            ws->preview.draw(canvas, content);
        } else {
            const int16_t midY = static_cast<int16_t>(content.y + (content.h - 32) / 2);
            canvas.drawBitmap1BppProgmem(static_cast<int16_t>(content.x + (content.w - 16) / 2),
                                         midY, gfx::icons::kImage16, 16, 16, true);
            font.drawTextCentered(canvas, content.x, static_cast<int16_t>(midY + 20),
                                  content.w, "...");
        }
        return;
    }
    if (!ws || !list_.count()) {
        if (content.intersects(damage)) {
            uikit::drawEmptyState(canvas, font, content, gfx::icons::kFolder24,
                                  tr(lang, StrId::kFilesEmptyDir),
                                  tr(lang, StrId::kFilesHintBackUp));
        }
        return;
    }

    // ListView draws each row before fetching the next one.
    char detail[32]{};
    char nameBuf[64]{};
    list_.render(canvas, font, damage, [&](uint16_t idx) -> uikit::ListItemView {
        if (idx == ws->count) return {tr(lang, StrId::kFilesRecentImage), nullptr, gfx::icons::kImage16, false, true};
        if (idx > ws->count) return {tr(lang, StrId::kRssTitle), nullptr, gfx::icons::kGlobe16, false, true};
        const auto& e = ws->entries[idx];
        const char* displayName = formatDisplayName(e.name, nameBuf, sizeof(nameBuf));
        if (simpleView_ == kSimpleInternal) {
            return {displayName, nullptr, gfx::icons::kFolder16, false, true};
        }
        if (simpleView_ == kSimpleRoot) {
            if (idx == 0u) {
                return {e.name, ws->storageText[0] ? ws->storageText : nullptr,
                        gfx::icons::kFolder16, false, true};
            }
            core::PartitionInfo info{};
            if (!findSimplePartition(simpleRootNumbers_[idx], info)) {
                return {e.name, nullptr, gfx::icons::kHardDrive16, false, false};
            }
            if (info.state == core::PartitionState::kMounted) {
                formatCapacity(info.freeBytes, info.totalBytes, detail, sizeof(detail));
                return {e.name, detail, gfx::icons::kHardDrive16, false, true};
            }
            return {e.name, partitionStateText(info.state, lang), gfx::icons::kHardDrive16, false, false};
        }
        const bool isFont = !e.isDir && vfs::hasExtensionIgnoreCase(e.name, ".rfnt");
        const bool isDel = !e.isDir && vfs::hasExtensionIgnoreCase(e.name, ".del");
        const uint8_t* icon = fileIcon(e, isFont, isDel);
        if (e.isDir) {
            if (std::strcmp(ws->currentDir, "/") == 0 && std::strncmp(e.name, "mnt/", 4) == 0) {
                char mountPath[sizeof(e.name) + 1u]{};
                std::snprintf(mountPath, sizeof(mountPath), "/%s", e.name);
                uint8_t partNum = 0u;
                if (vfs::parseSdPartitionPath(mountPath, &partNum)) {
                    core::PartitionInfo info{};
                    if (findSimplePartition(partNum, info) &&
                        info.state == core::PartitionState::kMounted &&
                        info.label[0] != '\0') {
                        std::snprintf(detail, sizeof(detail), "%s", info.label);
                        return {displayName, detail, gfx::icons::kHardDrive16, false, true};
                    }
                    return {displayName, tr(lang, StrId::kFilesDirTag), gfx::icons::kHardDrive16, false, true};
                }
            }
            return {displayName, tr(lang, StrId::kFilesDirTag), icon, false, true};
        }
        char fullPath[vfs::MountTable::kMaxPathLen];
        const bool hasPath = vfs::joinPath(ws->currentDir, e.name, fullPath, sizeof(fullPath));
        const bool isReading = !isImage(e) && hasPath && cfg_ && cfg_->lastBookPath[0] != '\0' &&
                               std::strcmp(cfg_->lastBookPath, fullPath) == 0;
        const bool isActiveFont = isFont && hasPath && cfg_ &&
                                  ((cfg_->readingFontPath[0] != '\0' &&
                                    std::strcmp(cfg_->readingFontPath, fullPath) == 0) ||
                                   (cfg_->uiFontPath[0] != '\0' &&
                                    std::strcmp(cfg_->uiFontPath, fullPath) == 0));
        if (isReading) {
            return uikit::ListItemView::statusBadge(displayName, tr(lang, StrId::kFilesTagReading),
                                                    icon, true);
        }
        if (isActiveFont) {
            return uikit::ListItemView::statusBadge(displayName, tr(lang, StrId::kFilesTagActive),
                                                    icon, true);
        }
        if (e.size >= 1024u * 1024u) {
            const uint32_t tenths = static_cast<uint32_t>((static_cast<uint64_t>(e.size) * 10u) / (1024u * 1024u));
            std::snprintf(detail, sizeof(detail), "%lu.%lu MB",
                          static_cast<unsigned long>(tenths / 10u),
                          static_cast<unsigned long>(tenths % 10u));
        } else if (e.size >= 1024u) {
            std::snprintf(detail, sizeof(detail), "%lu KB",
                          static_cast<unsigned long>((e.size + 512u) / 1024u));
        } else {
            std::snprintf(detail, sizeof(detail), "%lu B", static_cast<unsigned long>(e.size));
        }
        return uikit::ListItemView::plain(displayName, detail, icon, true);
    });
}

}  // namespace apps
