#include "inkapp_host.h"
#include "fhs_paths.h"

#include <cstdio>
#include <cstring>

namespace runtime::inkapp {
namespace {

// Unaligned little-endian words in the byte pool, not a persisted C++ struct.
uint32_t word(const uint8_t* p) {
    return p[0] | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}

void put(uint8_t* p, uint32_t n) {
    for (unsigned i = 0; i < 4; ++i) p[i] = n >> (8 * i);
}

}  // namespace

// The pinned pool contains [normalized path NUL | exact source | A | B | request].
// Only the identity and one record are published. The hash is a locator, never proof of ownership.
Code ForegroundHost::stepData(uint32_t budget) {
    char prefix[18];
    if (!vfs::formatSdPartitionPath(dataPartition_, prefix, sizeof(prefix)) || !fs_->isMounted(prefix))
        return Code::kRemoved;
    // The stream lends one path buffer for the entire run. The selected slot
    // cannot change during a load or read-back, even across short slices.
    if (phase_ == Phase::kLoad || verifying()) return readSlot(path_, budget);
    constexpr size_t capacity = vfs::VfsReadStream::kPathBytes;
    const int n = INKSLIP_SNPRINTF_P(path_, capacity, INKSLIP_PSTR("%s/InkSlip/data/%08x/%u.sav"), prefix,
                                    static_cast<unsigned>(core::checksum32(owner_, ownerLen_)),
                                    static_cast<unsigned>(slot_));
    if (n < 0 || static_cast<size_t>(n) >= capacity) return Code::kQuota;
    if (phase_ >= Phase::kRoot && phase_ <= Phase::kPublish) {
        auto* sd = fs_->sdStorage();
        vfs::ScopedSdWrite write(*fs_, sd, prefix);
        // Enabling writes schedules a fresh CID probe. Do it before resolving
        // the destination, so a same-number replacement never receives this write.
        if ((sd && !sd->ensureLoaded()) || !current()) return Code::kRemoved;
        if (fs_->isReadOnly(prefix)) return Code::kReadOnly;
        return publishData(path_, std::strlen(prefix));
    }
    return readSlot(path_, budget);
}

Code ForegroundHost::readSlot(const char* path, uint32_t budget) {
    const uint32_t recordSize = recordBytes();
    const uint32_t total = ownerLen_ + recordSize;
    if (phase_ == Phase::kSlot) {
        const auto st = fs_->stat(path);
        if (st.exists && (st.isDir || st.size != total)) {
            if (writing_) return Code::kDenied;
            corrupt_ = true;
        } else if (st.exists) {
            size_ = 0;
            phase_ = Phase::kLoad;
            return Code::kOk;
        }
    } else if (phase_ == Phase::kLoad || verifying()) {
        const bool verify = verifying();
        uint32_t n = total - size_;
        if (n > budget) n = budget;
        if (n > sizeof(data_)) n = sizeof(data_);
        if (fs_->readAt(path, size_, data_, n) != n) return verify ? Code::kUncertain : Code::kIo;
        // A slice may straddle the identity/record boundary. Never copy any
        // record bytes until the complete identity has matched.
        uint32_t compare = n;
        if (!verify) {
            if (size_ >= ownerLen_) compare = 0;
            else if (size_ + n > ownerLen_) compare = ownerLen_ - size_;
        }
        if (std::memcmp(data_, owner_ + size_, compare)) {
            if (verify) return Code::kUncertain;
            if (writing_) return Code::kDenied;
            corrupt_ = true;
            return nextSlot();
        }
        if (compare < n) std::memcpy(owner_ + size_ + compare + slot_ * recordSize, data_ + compare, n - compare);
        size_ += n;
        if (size_ < total) return Code::kOk;
        if (verify) {
            // A matching file cannot prove that the final sync/cleanup succeeded.
            if (phase_ == Phase::kVerifyFailed) return Code::kUncertain;
            size_ = length_;
            phase_ = Phase::kDone;
            return Code::kOk;
        }
        present_ |= 1u << slot_;
        auto* record = owner_ + ownerLen_ + slot_ * recordSize;
        if (!word(record) || word(record + recordSize - 4) != core::checksum32(record, recordSize - 4)) {
            std::memset(record, 0, recordSize);
            corrupt_ = true;
        }
    }
    return nextSlot();
}

Code ForegroundHost::nextSlot() {
    if (slot_ == 1) return applyData();
    slot_ = 1;
    phase_ = Phase::kSlot;
    return Code::kOk;
}

Code ForegroundHost::publishData(char* path, size_t prefix) {
    if (phase_ == Phase::kPublish) {
        const size_t total = ownerLen_ + recordBytes();
        const bool ok = (present_ & (1u << slot_)) ? fs_->writeAll(path, owner_, total)
                                                   : fs_->writeNew(path, owner_, total);
        // Preserve the old single-write failure timing. A failed part publication
        // can already be visible (FAT backup cleanup); inspect it, never replay it.
        if (!ok && recordBytes() == kRecord) return Code::kUncertain;
        size_ = 0;
        phase_ = ok ? Phase::kVerify : Phase::kVerifyFailed;
    } else {
        if (phase_ == Phase::kRoot) path[prefix + sizeof("/InkSlip") - 1] = 0;
        if (phase_ == Phase::kDataDir) path[prefix + sizeof("/InkSlip/data") - 1] = 0;
        if (phase_ == Phase::kInstall) *std::strrchr(path, '/') = 0;
        if (!fs_->mkdir(path)) return Code::kIo;
        phase_ = phase_ == Phase::kRoot ? Phase::kDataDir :
                 phase_ == Phase::kDataDir ? Phase::kInstall : Phase::kPublish;
    }
    return Code::kOk;
}

Code ForegroundHost::applyData() {
    auto* record = owner_ + ownerLen_;
    const uint32_t recordSize = recordBytes();
    const uint32_t quota = dataQuota();
    const auto* request = record + 2 * recordSize;
    const uint32_t a = word(record), b = word(record + recordSize);
    if (!a && !b && corrupt_) return Code::kIo;
    if (b && (!a || static_cast<int32_t>(b - a) > 0)) {
        std::memcpy(record, record + recordSize, recordSize);
        slot_ = 0;
    } else {
        slot_ = a ? 1 : 0;
    }
    phase_ = Phase::kDone;
    size_ = 0;
    if (!request[0]) {
        directory_ = true;
        return Code::kOk;
    }

    // [sequence | (name length, content length, name, content)* | zero padding | checksum]
    auto* const end = record + recordSize - 4;
    auto* p = record + 4;
    uint8_t* found = nullptr;
    unsigned bytes = 0;
    while (p < end && *p) {
        if (end - p < 2 || p[0] > kName || p[1] > quota || end - p < 2 + p[0] + p[1]) return Code::kIo;
        if (*p == *request && !std::memcmp(p + 2, request + 2, *p)) {
            if (found) return Code::kIo;
            found = p;
        }
        bytes += p[1];
        p += 2 + p[0] + p[1];
    }
    if (bytes > quota) return Code::kIo;
    if (!writing_) {
        if (!found) return Code::kNotFound;
        size_ = found[1];
        if (offset_ > size_) return Code::kInvalid;
        done_ = length_ < size_ - offset_ ? length_ : size_ - offset_;
        std::memcpy(data_, found + 2 + *found + offset_, done_);
        return Code::kOk;
    }
    const unsigned next = 2 + request[0] + length_;
    if (found) {
        if (!replace_) return Code::kExists;
        if (found[1] == length_ && !std::memcmp(found, request, next)) {
            size_ = length_;
            return Code::kOk;
        }
        const unsigned old = 2 + found[0] + found[1];
        bytes -= found[1];
        p -= old;
        std::memmove(found, found + old, p - found);
    }
    if (bytes + length_ > quota || static_cast<unsigned>(end - p) < next) return Code::kQuota;
    std::memcpy(p, request, next);
    std::memset(p + next, 0, end - p - next);
    uint32_t sequence = word(record) + 1;
    put(record, sequence ? sequence : 1);
    put(end, core::checksum32(record, recordSize - 4));
    // A verified snapshot already proves that the installation directory exists.
    phase_ = present_ ? Phase::kPublish : Phase::kRoot;
    return Code::kOk;
}

}  // namespace runtime::inkapp
