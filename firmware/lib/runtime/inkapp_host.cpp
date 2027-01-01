#include "inkapp_host.h"
#include "inkapp_program.h"
#include "fhs_paths.h"
#include "utf8.h"

#include <cstring>

namespace runtime::inkapp {

Session ForegroundHost::info() const {
    constexpr uint16_t pathBytes = vfs::MountTable::kMaxPathLen - 1;
    return {id_, grants_, {Program::kMaxBytes, sizeof(Program), 16, 4, 32, kSlots,
                           pathBytes, pathBytes, sizeof(data_), dataPartition_ ? dataQuota() : 0u, kMaxDelayMs}};
}

core::Status ForegroundHost::prepare(Program& app, vfs::MountTable& fs, vfs::VfsReadStream& source, IHttpGet* get) {
#if defined(INKSLIP_INKAPP_GET)
    if (get && get->origin && (!std::strncmp(get->origin, "https://", 8) || !std::strncmp(get->origin, "http://", 7)))
        get_ = get;
#endif
    dataPartition_ = fs.firstSdPartition();
    Program::Installation install{source.path(), kScratch};
#if defined(INKSLIP_INKAPP_JSON)
    install.partScratch = kPartScratch;
    install.partQuota = kPartQuota;
#endif
    const auto status = app.prepare(source, this, kTimer | kPackage | networkGrant() | (dataPartition_ ? kData : 0), &install);
    if (!status) return status;
#if defined(INKSLIP_INKAPP_GET)
    if (get_) {
        const char* origin = app.getOrigin();
        if (!origin || std::strcmp(origin, get_->origin)) {
            get_ = nullptr;
            if (app.required() & kNet) return core::Status::Fail(core::ErrorCode::kUnsupported);
        }
    }
#endif
#if defined(INKSLIP_INKAPP_JSON)
    parts_ = install.scratch == kPartScratch;
#endif
    owner_ = install.bytes;
    ownerLen_ = install.size;
    if (!owner_ && (app.requested() & kData)) dataPartition_ = 0;
    if ((owner_ || get_ || (app.requested() & kPackage)) && !bindPackage(fs, source))
        return core::Status::Fail(core::ErrorCode::kUnsupported);
    return status;
}

bool ForegroundHost::bindPackage(vfs::MountTable& fs, vfs::VfsReadStream& source) {
    if (!id_ || fs_ || !source.isOpen() || !vfs::parseSdPartitionPath(source.path(), &partition_) ||
        !vfs::hasExtensionIgnoreCase(source.path(), ".inkapp")) return false;
    static_assert(vfs::MountTable::kMaxPathLen <= 256);
    path_ = source.releasePath();
    rootLen_ = std::strlen(path_);
    fs_ = &fs;
    generation_ = fs.generation();
    return true;
}

bool ForegroundHost::current() const {
    if (!fs_) return true;
    char prefix[18];
    return generation_ == fs_->generation() && vfs::formatSdPartitionPath(partition_, prefix, sizeof(prefix)) &&
           fs_->isMounted(prefix);
}

Code ForegroundHost::check(Ticket t, uint32_t grant) const {
    if (!id_ || t.session != id_ || t.sequence <= last_) return Code::kStale;
    if (!(grants_ & grant)) return Code::kDenied;
    return current() ? Code::kOk : Code::kRemoved;
}

Code ForegroundHost::reserve(Ticket t, uint32_t delay) {
    if (!submitted_ || now_ - window_ >= 1000u) {
        window_ = now_;
        submitted_ = 0;
    }
    if (submitted_ >= 8) return Code::kQuota;
    for (auto& slot : slots_) {
        if (slot.sequence) continue;
        last_ = t.sequence;
        slot = {t.sequence, now_ + delay, Code::kOk};
        if (!delay) io_ = &slot; // Only I/O is ready immediately.
        ++submitted_;
        return Code::kOk;
    }
    return Code::kBusy;
}

Code ForegroundHost::timerAfter(Ticket t, const TimerAfter& args) {
    const Code code = check(t, kTimer);
    if (code != Code::kOk) return code;
    if (!args.delayMs) return Code::kInvalid;
    if (args.delayMs > kMaxDelayMs) return Code::kQuota;
    return reserve(t, args.delayMs);
}

Code ForegroundHost::httpRequest(Ticket t, const HttpRequest& args) {
#if defined(INKSLIP_INKAPP_GET)
    if (!get_) return Code::kUnsupported;
    Code code = check(t, networkGrant());
    if (code != Code::kOk) return code;
    if (io_) return Code::kBusy;
    if (args.method != Method::kGet || args.headers.size || args.body.size) return Code::kUnsupported;
    if (!args.timeoutMs || !args.url.data) return Code::kInvalid;
    if (args.timeoutMs > kMaxDelayMs || args.url.size >= vfs::MountTable::kMaxPathLen) return Code::kQuota;
    const auto n = std::strlen(get_->origin);
    const auto url = args.url;
    if (url.size < n || std::memcmp(url.data, get_->origin, n) ||
        (url.size > n && url.data[n] != '/' && url.data[n] != '?')) return Code::kDenied;
    for (uint32_t i = n; i < url.size; ++i) {
        const auto c = static_cast<uint8_t>(url.data[i]);
        if (c <= 32 || c == 127 || c == '#' || c == '\\') return Code::kInvalid;
    }
    code = reserve(t, 0);
    if (code != Code::kOk) return code;
    code = get_->begin(url, args.timeoutMs, data_, sizeof(data_));
    if (code != Code::kOk) {
        --submitted_;
        *io_ = {};
        io_ = nullptr;
        return code;
    }
    phase_ = Phase::kGet;
    offset_ = args.timeoutMs; // File offset and GET timeout are mutually exclusive.
    size_ = status_ = done_ = 0;
    directory_ = false;
    return Code::kOk;
#else
    return Code::kUnsupported;
#endif
}

Code ForegroundHost::fsStat(Ticket t, const FsStat& args) {
    return queueFile(t, args.path, 0, 0);
}

Code ForegroundHost::fsRead(Ticket t, const FsRead& args) {
    if (!args.length) return Code::kInvalid;
    return queueFile(t, args.path, args.offset, args.length);
}

Code ForegroundHost::fsWrite(Ticket t, const FsWrite& args) {
    return queueFile(t, args.path, 0, args.data.size, &args);
}

#if defined(INKSLIP_INKAPP_JSON)
Code ForegroundHost::fsWritePart(Ticket t, const FsWritePart& args) {
    if (!parts_) return Code::kUnsupported;
    const Code checkResult = check(t, kDataWrite);
    if (checkResult != Code::kOk) return checkResult;
    if (io_) return Code::kBusy;
    if (!args.data.size) return Code::kInvalid;
    if (args.offset >= kPartQuota || args.data.size > kPartQuota - args.offset ||
        (!args.final && args.offset + args.data.size == kPartQuota)) return Code::kQuota;
    // The two record buffers are disposable until the last part. Only the
    // request after them is retained, never an open file or writable mount.
    auto* records = owner_ + ownerLen_;
    auto* request = records + 2 * kPartRecord;
    uint32_t started = now_;
    if (args.offset) {
        if (!staged_ || args.offset != request[1] || replace_ != args.replace || !args.path.data ||
            args.path.size != 6u + request[0] || std::memcmp(args.path.data + 6, request + 2, request[0]))
            return Code::kInvalid;
        std::memcpy(&started, records, sizeof(started));
        if (now_ - started >= kMaxDelayMs) {
            staged_ = false;
            return Code::kTimeout;
        }
    }
    const FsWrite write{args.path, args.data, args.replace};
    const Code code = queueFile(t, args.path, args.offset, args.data.size, &write);
    if (code != Code::kOk) return code;
    if (!args.final) std::memcpy(records, &started, sizeof(started));
    io_->due = started; // The deadline covers the entire sequence, including verification.
    request[1] = length_ = args.offset + args.data.size;
    if (!args.final) phase_ = Phase::kStage;
    return Code::kOk;
}
#endif

Code ForegroundHost::queueFile(Ticket t, Text path, uint32_t offset, uint32_t length, const FsWrite* write) {
    const bool save = path.data && path.size >= 6 && !INKSLIP_PGM_STRNCMP(path.data, INKSLIP_PSTR("data:/"), 6);
    if (write && !save) return Code::kDenied;
    Code code = check(t, save ? (write ? kDataWrite : kDataRead) : kPackage);
    if (code != Code::kOk) return code;
    if (io_) return Code::kBusy;
    if (path.size >= vfs::MountTable::kMaxPathLen) return Code::kQuota;
    if (!save && (!path.data || path.size < 5 || INKSLIP_PGM_STRNCMP(path.data, INKSLIP_PSTR("pkg:/"), 5))) return Code::kDenied;
    const auto tail = path.size - (save ? 6 : 5);
    if (length > sizeof(data_) || (save ? tail > kName : rootLen_ + tail + (tail != 0) >= vfs::MountTable::kMaxPathLen))
        return Code::kQuota;
    if ((!tail && (write || length)) || (write && length && !write->data.data)) return Code::kInvalid;
    const char* name = path.data + (save ? 6 : 5);
    if (save && std::memchr(name, '/', tail)) return Code::kInvalid;
    if (!gfx::isValidUtf8(name, tail)) return Code::kInvalid;
    // Reject rather than normalize: FAT can trim spaces and dots from a component.
    for (uint32_t i = 0; i < tail; ++i) {
        const auto c = static_cast<uint8_t>(name[i]);
        if (c < 32 || c == 127 || c == ':' || c == '\\' ||
            ((!i || name[i - 1] == '/') && (c == '/' || c == ' ')) ||
            ((i + 1 == tail || name[i + 1] == '/') && (c == '/' || c == '.' || c == ' ')))
            return Code::kInvalid;
    }
    code = reserve(t, 0);
    if (code != Code::kOk) return code;
#if defined(INKSLIP_INKAPP_GET)
    status_ = 0;
#endif
    offset_ = offset;
    length_ = length;
    done_ = 0;
    size_ = 0;
    directory_ = false;
    if (save) {
        auto* records = owner_ + ownerLen_;
#if defined(INKSLIP_INKAPP_JSON)
        staged_ = false;
#endif
        std::memset(records, 0, 2 * recordBytes());
        auto* request = records + 2 * recordBytes();
        request[0] = tail;
        request[1] = length;
        std::memcpy(request + 2, name, tail);
        if (write && length) std::memcpy(request + 2 + tail + offset, write->data.data, length);
        writing_ = write != nullptr;
        replace_ = write && write->replace;
        slot_ = present_ = 0;
        corrupt_ = false;
        phase_ = Phase::kSlot;
    } else {
        // Storage borrows the same path while it owns the single I/O slot.
        // Only a storage-enabled run can overwrite the original package stem.
        constexpr size_t suffix = sizeof(".assets") - 1;
        static_assert(suffix == sizeof(".inkapp") - 1);
        char* end = path_ + rootLen_;
        if (owner_) std::memcpy(path_, owner_, rootLen_ - suffix);
        INKSLIP_PGM_MEMCPY(end - suffix, INKSLIP_PSTR(".assets"), suffix);
        if (tail) {
            *end++ = '/';
            std::memcpy(end, name, tail);
        }
        end[tail] = '\0';
        phase_ = Phase::kStat;
    }
    return Code::kOk;
}

void ForegroundHost::step(const core::TaskBudget& budget) {
    if (!io_ || phase_ == Phase::kDone || !budget.maxUnits) return;
#if defined(INKSLIP_INKAPP_GET)
    if (phase_ == Phase::kGet) {
        if (!current()) io_->code = Code::kRemoved;
        else if (now_ - io_->due >= offset_) io_->code = Code::kTimeout;
        else if (!get_->poll(io_->code, status_, size_)) return;
        else if (io_->code == Code::kOk) {
            if (size_ > sizeof(data_)) io_->code = Code::kQuota;
            else if (status_ < 100 || status_ > 599) io_->code = Code::kIo;
            else done_ = size_;
        }
        get_->stop();
        phase_ = Phase::kDone;
        io_->due = now_;
        return;
    }
#endif
    if (!current()) io_->code = Code::kRemoved;
    else if (now_ - io_->due >= kMaxDelayMs)
        io_->code = verifying() ? Code::kUncertain : Code::kTimeout;
#if defined(INKSLIP_INKAPP_JSON)
    else if (phase_ == Phase::kStage) {
        staged_ = true;
        size_ = length_;
    }
#endif
    else if (phase_ >= Phase::kSlot) {
        io_->code = stepData(budget.maxUnits);
        if (!current()) io_->code = Code::kRemoved;
        if (io_->code == Code::kOk && phase_ != Phase::kDone) return;
    } else if (phase_ == Phase::kStat) {
        const auto st = fs_->stat(path_);
        if (!current()) io_->code = Code::kRemoved;
        else if (!st.exists) io_->code = Code::kNotFound;
        else if ((!path_[rootLen_] && !st.isDir) || (length_ && (st.isDir || offset_ > st.size)))
            io_->code = Code::kInvalid;
        else {
            directory_ = st.isDir;
            size_ = st.isDir ? 0 : st.size;
            if (length_ > size_ - offset_) length_ = size_ - offset_;
            if (length_) {
                phase_ = Phase::kRead;
                return;
            }
        }
    } else {
        const uint32_t left = length_ - done_;
        const uint32_t n = left < budget.maxUnits ? left : budget.maxUnits;
        const auto got = fs_->readAt(path_, offset_ + done_, data_ + done_, n);
        if (!current()) io_->code = Code::kRemoved;
        else if (got != n) io_->code = Code::kIo;
        else {
            done_ += n;
            if (done_ < length_) return;
        }
    }
    phase_ = Phase::kDone;
    io_->due = now_;
}

bool ForegroundHost::ready(uint8_t pending) const {
    unsigned occupied = 0;
    for (const auto& slot : slots_) {
        if (!slot.sequence) continue;
        if (static_cast<int32_t>(now_ - slot.due) >= 0) return true;
        ++occupied;
    }
    return occupied != pending; // A deferred interpreter rejection.
}

Reply ForegroundHost::poll() {
    Slot* first = nullptr;
    for (auto& slot : slots_) {
        if (!slot.sequence || (&slot == io_ && phase_ != Phase::kDone) ||
            static_cast<int32_t>(now_ - slot.due) < 0) continue;
        if (!first || static_cast<int32_t>(slot.due - first->due) < 0 ||
            (slot.due == first->due && slot.sequence < first->sequence)) first = &slot;
    }
    if (!first) return {};
    Reply result{{id_, first->sequence}, first->code};
    if (first == io_) {
        if (result.code == Code::kOk) {
#if defined(INKSLIP_INKAPP_GET)
            result.status = status_;
#endif
            result.directory = directory_;
            result.size = size_;
            if (done_) result.data = {data_, done_};
        }
        io_ = nullptr;
    }
    *first = {};
    return result;
}

Code ForegroundHost::cancel(Ticket t) {
    if (!id_ || t.session != id_ || !t.sequence) return Code::kStale;
    for (auto& slot : slots_) {
        if (slot.sequence != t.sequence) continue;
        if (&slot == io_ ? phase_ != Phase::kDone : static_cast<int32_t>(now_ - slot.due) < 0) {
            if (&slot == io_ && verifying()) return Code::kOk; // Already published.
            if (&slot == io_) {
#if defined(INKSLIP_INKAPP_GET)
                if (get_ && phase_ == Phase::kGet) get_->stop();
#endif
                phase_ = Phase::kDone;
            }
            slot.due = now_;
            slot.code = Code::kCancelled;
        }
        return Code::kOk;
    }
    return Code::kStale;
}

void ForegroundHost::close() {
#if defined(INKSLIP_INKAPP_GET)
    if (get_ && phase_ == Phase::kGet) get_->stop();
    get_ = nullptr;
#endif
#if defined(INKSLIP_INKAPP_JSON)
    staged_ = parts_ = false;
#endif
    id_ = grants_ = 0;
    fs_ = nullptr;
    owner_ = nullptr;
    dataPartition_ = 0;
    path_ = nullptr;
    io_ = nullptr;
    for (auto& slot : slots_) slot = {};
}

}  // namespace runtime::inkapp
