#include "net/transfer_server_internal.h"

namespace net {

bool TransferServer::normalizeUserPathArg(const char* name, char* out, size_t cap, bool allowRoot) {
    if (!server_.hasArg(name)) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return false;
    }
    const String raw = server_.arg(name);
    if (!vfs::normalizePath(raw.c_str(), out, cap) ||
        (!allowRoot && !vfs::isUserVisiblePath(out)) ||
        (allowRoot && std::strcmp(out, "/") != 0 && !vfs::isUserVisiblePath(out))) {
        sendError(api::kErrForbiddenPath, api::kErrForbiddenPathStatus);
        return false;
    }
    return true;
}

void TransferServer::handleFsList() {
    if (!authorize(services::AuthLevel::kToken, false)) return;
    char path[vfs::MountTable::kMaxPathLen];
    if (!normalizeUserPathArg("path", path, sizeof(path), true)) return;
    runtime::TransferWorkspace* ws = rt_.arena().transfer();
    if (!ws || !rt_.vfs()) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    if (std::strcmp(path, "/") != 0) {
        const core::VfsStat st = rt_.vfs()->stat(path);
        if (!st.exists || !st.isDir) {
            sendError(api::kErrNotFound, api::kErrNotFoundStatus);
            return;
        }
    }
    vfs::FileBrowser browser(*rt_.vfs(), rt_.sdStorage());
    auto listView = ws->fileEntries.view();
    const size_t count = browser.list(path, listView, nullptr, rt_.config().showSystemFilesEnabled);
    ws->fileEntries.syncFrom(listView);
    JsonWriter w;
    beginJson(200, w);
    w.objectStart();
    w.key(PGM_C(api::kModelFsListResponsePath));
    w.str(path);
    w.key(PGM_C(api::kModelFsListResponseEntries));
    w.arrayStart();
    for (size_t i = 0; i < count; ++i) {
        const core::DirListItem& entry = ws->fileEntries.items[i];
        w.objectStart();
        w.key(PGM_C(api::kModelFsEntryName));
        w.str(ws->fileEntries.nameAt(i));
        w.key(PGM_C(api::kModelFsEntrySize));
        w.u32(entry.size);
        w.key(PGM_C(api::kModelFsEntryIsDir));
        w.boolean(entry.isDir);
        w.objectEnd();
    }
    w.arrayEnd();
    w.objectEnd();
    endJson(w);
}

void TransferServer::handleFsDownload() {
    if (!authorize(services::AuthLevel::kToken, false)) return;
    char path[vfs::MountTable::kMaxPathLen];
    if (!normalizeUserPathArg("path", path, sizeof(path), false)) return;
    if (!rt_.vfs()) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    const core::VfsStat st = rt_.vfs()->stat(path);
    if (!st.exists || st.isDir) {
        sendError(api::kErrNotFound, api::kErrNotFoundStatus);
        return;
    }
    runtime::TransferWorkspace* ws = rt_.arena().transfer();
    if (!ws) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    server_.sendHeader(String(F("Cache-Control")), api::kHeaderCacheControl);
    server_.setContentLength(st.size);
    server_.send(200, String(F("application/octet-stream")), String());
    uint32_t offset = 0u;
    while (offset < st.size) {
        const size_t want = (st.size - offset) < sizeof(ws->ioBuf) ? st.size - offset : sizeof(ws->ioBuf);
        const size_t got = rt_.vfs()->readAt(path, offset, ws->ioBuf, want);
        if (got == 0u || got > want) {
            // Headers already advertised the full file. Signal a truncated response.
            server_.client().stop();
            return;
        }
        server_.sendContent(reinterpret_cast<const char*>(ws->ioBuf), got);
        offset += static_cast<uint32_t>(got);
        platform::yieldCpu();
    }
}

void TransferServer::clearDeletedConfigRefs(const char* deletedPath) {
    if (!deletedPath || !deletedPath[0]) return;
    auto& cfg = rt_.config();
    auto& st = rt_.mutableState();
    bool configChanged = false;
    bool uiFontChanged = false;
    if (cfg.lastBookPath[0] != '\0' && vfs::pathHasPrefix(cfg.lastBookPath, deletedPath)) {
        cfg.lastBookPath[0] = '\0';
        cfg.lastBookOffset = 0u;
        configChanged = true;
    }
    if (st.pendingBookPath[0] != '\0' && vfs::pathHasPrefix(st.pendingBookPath, deletedPath)) {
        st.pendingBookPath[0] = '\0';
    }
    if (cfg.readingFontPath[0] != '\0' && vfs::pathHasPrefix(cfg.readingFontPath, deletedPath)) {
        cfg.readingFontPath[0] = '\0';
        configChanged = true;
    }
    if (cfg.uiFontPath[0] != '\0' && vfs::pathHasPrefix(cfg.uiFontPath, deletedPath)) {
        cfg.uiFontPath[0] = '\0';
        configChanged = true;
        uiFontChanged = true;
    }
    if (uiFontChanged) (void)rt_.reloadUiFont(true, true);
    if (configChanged) (void)rt_.commands().push(core::Command::simple(core::CommandType::kSaveConfig));
}

void TransferServer::updateMovedConfigRefs(const char* fromPath, const char* toPath) {
    if (!fromPath || !toPath || !fromPath[0] || !toPath[0]) return;
    auto& cfg = rt_.config();
    auto& st = rt_.mutableState();
    const size_t toLen = std::strlen(toPath);
    bool configChanged = false;
    bool uiFontChanged = false;
    if (std::strcmp(cfg.lastBookPath, fromPath) == 0 && toLen < sizeof(cfg.lastBookPath)) {
        std::memcpy(cfg.lastBookPath, toPath, toLen + 1u);
        configChanged = true;
    }
    if (std::strcmp(st.pendingBookPath, fromPath) == 0 && toLen < sizeof(st.pendingBookPath)) {
        std::memcpy(st.pendingBookPath, toPath, toLen + 1u);
    }
    if (std::strcmp(cfg.readingFontPath, fromPath) == 0 && toLen < sizeof(cfg.readingFontPath)) {
        std::memcpy(cfg.readingFontPath, toPath, toLen + 1u);
        configChanged = true;
    }
    if (std::strcmp(cfg.uiFontPath, fromPath) == 0 && toLen < sizeof(cfg.uiFontPath)) {
        std::memcpy(cfg.uiFontPath, toPath, toLen + 1u);
        configChanged = true;
        uiFontChanged = true;
    }
    if (uiFontChanged) (void)rt_.reloadUiFont(true, true);
    if (configChanged) (void)rt_.commands().push(core::Command::simple(core::CommandType::kSaveConfig));
}

void TransferServer::handleFsUploadChunk() {
    HTTPUpload& upload = server_.upload();
    if (upload.status == UPLOAD_FILE_START) {
        if (uploadWriter_) {
            uploadWriter_->abort();
            uploadWriter_ = nullptr;
        }
        uploadSeen_ = true;
        uploadFailed_ = false;
        uploadErrStatus_ = 0u;
        uploadErrCode_[0] = '\0';
        uploadPath_[0] = '\0';
        uploadAuthorized_ = checkAuthNoSend(services::AuthLevel::kToken, true,
                                            uploadErrStatus_, uploadErrCode_);
        if (!uploadAuthorized_) {
            uploadFailed_ = true;
            return;
        }
        if (!server_.hasArg("path")) {
            uploadErrStatus_ = api::kErrBadRequestStatus;
            INKSLIP_PGM_STRNCPY(uploadErrCode_, api::kErrBadRequest, sizeof(uploadErrCode_) - 1u);
            uploadErrCode_[sizeof(uploadErrCode_) - 1u] = '\0';
            uploadFailed_ = true;
            return;
        }
        const String raw = server_.arg("path");
        if (!vfs::normalizePath(raw.c_str(), uploadPath_, sizeof(uploadPath_)) ||
            !vfs::isUserVisiblePath(uploadPath_) ||
            services::isUserRootItself(uploadPath_)) {
            uploadErrStatus_ = api::kErrForbiddenPathStatus;
            INKSLIP_PGM_STRNCPY(uploadErrCode_, api::kErrForbiddenPath, sizeof(uploadErrCode_) - 1u);
            uploadErrCode_[sizeof(uploadErrCode_) - 1u] = '\0';
            uploadFailed_ = true;
            return;
        }
        if (!rt_.vfs()) {
            uploadFailed_ = true;
            return;
        }
        uploadWriter_ = rt_.vfs()->openWriteStream(uploadPath_);
        if (!uploadWriter_) uploadFailed_ = true;
        return;
    }
    if (!uploadAuthorized_ || uploadFailed_ || !uploadWriter_) return;
    if (upload.status == UPLOAD_FILE_WRITE) {
        if (!uploadWriter_->write(upload.buf, upload.currentSize)) {
            uploadWriter_->abort();
            uploadWriter_ = nullptr;
            uploadFailed_ = true;
        }
    } else if (upload.status == UPLOAD_FILE_END) {
        if (!uploadWriter_->commit()) uploadFailed_ = true;
        uploadWriter_ = nullptr;
    } else if (upload.status == UPLOAD_FILE_ABORTED) {
        uploadWriter_->abort();
        uploadWriter_ = nullptr;
        uploadFailed_ = true;
    }
}

void TransferServer::handleFsUploadRequest() {
    const bool seen = uploadSeen_;
    const bool failed = uploadFailed_;
    const uint16_t errStatus = uploadErrStatus_;
    char errCode[sizeof(uploadErrCode_)]{};
    std::memcpy(errCode, uploadErrCode_, sizeof(errCode));

    uploadSeen_ = false;
    uploadAuthorized_ = false;
    uploadFailed_ = false;
    uploadErrStatus_ = 0u;
    uploadErrCode_[0] = '\0';

    if (uploadWriter_) {
        uploadWriter_->abort();
        uploadWriter_ = nullptr;
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    if (!seen) {
        if (!authorize(services::AuthLevel::kToken, true)) return;
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    if (errStatus != 0u && errCode[0] != '\0') {
        sendErrorRaw(errCode, errStatus);
        return;
    }
    if (failed) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    sendOk();
}

void TransferServer::handleFsMkdir() {
    if (!authorize(services::AuthLevel::kToken, true)) return;
    char path[vfs::MountTable::kMaxPathLen];
    if (!normalizeUserPathArg("path", path, sizeof(path), false) || !rt_.vfs()) return;
    vfs::FileBrowser browser(*rt_.vfs(), rt_.sdStorage());
    if (!browser.mkdir(path)) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    sendOk();
}

void TransferServer::handleFsMove() {
    if (!authorize(services::AuthLevel::kToken, true)) return;
    runtime::TransferWorkspace* ws = rt_.arena().transfer();
    if (!ws || !rt_.vfs()) {
        sendError(api::kErrInternal, api::kErrInternalStatus);
        return;
    }
    static_assert(sizeof(ws->ioBuf) >= vfs::MountTable::kMaxPathLen * 4u);
    char* from = reinterpret_cast<char*>(ws->ioBuf);
    char* to = from + vfs::MountTable::kMaxPathLen;
    char* rawFrom = to + vfs::MountTable::kMaxPathLen;
    char* rawTo = rawFrom + vfs::MountTable::kMaxPathLen;
    String body = server_.arg(String(F("plain")));
    if (body.length() == 0u || body.length() > 512u ||
        !services::jsonFindString(body.c_str(), "from", rawFrom, vfs::MountTable::kMaxPathLen) ||
        !services::jsonFindString(body.c_str(), "to", rawTo, vfs::MountTable::kMaxPathLen)) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    const services::PolicyError policy =
        services::checkMove(rawFrom, rawTo, from, to, vfs::MountTable::kMaxPathLen);
    if (policy == services::PolicyError::kCrossMount) {
        sendError(api::kErrCrossMount, api::kErrCrossMountStatus);
        return;
    }
    if (policy == services::PolicyError::kForbiddenPath) {
        sendError(api::kErrForbiddenPath, api::kErrForbiddenPathStatus);
        return;
    }
    if (policy != services::PolicyError::kOk || !rt_.vfs()) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    vfs::FileBrowser browser(*rt_.vfs(), rt_.sdStorage());
    if (!browser.rename(from, to)) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    updateMovedConfigRefs(from, to);
    sendOk();
}

void TransferServer::handleFsDelete() {
    if (!authorize(services::AuthLevel::kToken, true)) return;
    if (server_.hasArg("soft") && server_.arg("soft") == "1") {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    char path[vfs::MountTable::kMaxPathLen];
    if (!normalizeUserPathArg("path", path, sizeof(path), false) || !rt_.vfs()) return;
    const core::VfsStat st = rt_.vfs()->stat(path);
    if (st.exists && !st.isDir) {
        reader::BookRepository repo(*rt_.vfs());
        (void)repo.deleteBookState(path);
    }
    vfs::FileBrowser browser(*rt_.vfs(), rt_.sdStorage());
    if (!browser.remove(path)) {
        sendError(api::kErrBadRequest, api::kErrBadRequestStatus);
        return;
    }
    clearDeletedConfigRefs(path);
    sendOk();
}

bool TransferServer::loadBookState(const char* path, runtime::TransferWorkspace& ws) {
    if (!rt_.vfs() || !ws.bookStream.open(*rt_.vfs(), path)) return false;
    if (!reader::computeBookIdentity(ws.bookStream, path, ws.bookIdentity)) return false;
    char statePath[64];
    if (!vfs::bookStatePathByIdentity(ws.bookIdentity.contentKey(), ws.bookIdentity.fileSize,
                                     statePath, sizeof(statePath))) return false;
    vfs::VfsRecordStore store(*rt_.vfs(), statePath);
    return ws.bookState.load(store, ws.bookIdentity);
}

void TransferServer::handleBookStateGet() {
    if (!authorize(services::AuthLevel::kToken, false)) return;
    char path[vfs::MountTable::kMaxPathLen];
    if (!normalizeUserPathArg("path", path, sizeof(path), false) || !rt_.vfs()) return;
    const core::VfsStat st = rt_.vfs()->stat(path);
    if (!st.exists || st.isDir) {
        sendError(api::kErrNotFound, api::kErrNotFoundStatus);
        return;
    }
    runtime::TransferWorkspace* ws = rt_.arena().transfer();
    if (!ws || !loadBookState(path, *ws)) {
        sendError(api::kErrNotFound, api::kErrNotFoundStatus);
        return;
    }
    JsonWriter w;
    beginJson(200, w);
    w.objectStart();
    w.key(PGM_C(api::kModelBookStateResponsePath));
    w.str(path);
    w.key(PGM_C(api::kModelBookStateResponseFileSize));
    w.u32(ws->bookIdentity.fileSize);
    w.key(PGM_C(api::kModelBookStateResponseHasResume));
    w.boolean(ws->bookState.hasResume());
    w.key(PGM_C(api::kModelBookStateResponseResumeOffset));
    w.u32(ws->bookState.resumeOffset());
    w.key(PGM_C(api::kModelBookStateResponsePreference));
    w.u32(static_cast<uint32_t>(ws->bookState.preference()));
    w.key(PGM_C(api::kModelBookStateResponseBookmarks));
    w.arrayStart();
    for (uint8_t i = 0; i < ws->bookState.bookmarkCount(); ++i) w.u32(ws->bookState.bookmarkAt(i));
    w.arrayEnd();
    w.objectEnd();
    endJson(w);
}

void TransferServer::handleBookStateDelete() {
    if (!authorize(services::AuthLevel::kToken, true)) return;
    char path[vfs::MountTable::kMaxPathLen];
    if (!normalizeUserPathArg("path", path, sizeof(path), false) || !rt_.vfs()) return;
    reader::BookRepository repo(*rt_.vfs());
    if (!repo.deleteBookState(path)) {
        sendError(api::kErrNotFound, api::kErrNotFoundStatus);
        return;
    }
    sendOk();
}

}  // namespace net
