#pragma once

#include "cooperative_task.h"
#include "inkapp_host_generated.h"
#include "mount_table.h"

namespace runtime::inkapp {

class Program;

// Optional platform service. The origin is immutable and outlives the run.
// begin copies the URL. The response buffer is borrowed only until stop().
class IHttpGet {
public:
    explicit IHttpGet(const char* allowedOrigin) : origin(allowedOrigin) {}
    virtual ~IHttpGet() = default;
    const char* const origin;
    virtual Code begin(Text url, uint32_t timeoutMs, uint8_t* dst, uint32_t capacity) = 0;
    virtual bool poll(Code& code, uint16_t& status, uint32_t& received) = 0;
    virtual void stop() = 0;
};

// One foreground run. Only Files advances time and grants capabilities.
class ForegroundHost final : public IHost {
public:
    static constexpr uint32_t kTimer = capabilityBit(Capability::kTimer);
    static constexpr uint32_t kPackage = capabilityBit(Capability::kPkgRead);
    static constexpr uint32_t kDataRead = capabilityBit(Capability::kDataRead);
    static constexpr uint32_t kDataWrite = capabilityBit(Capability::kDataWrite);
    static constexpr uint32_t kData = kDataRead | kDataWrite;
#if defined(INKSLIP_INKAPP_GET)
    static constexpr uint32_t kNet = capabilityBit(Capability::kNetHttp) | capabilityBit(Capability::kNetHttps);
#else
    static constexpr uint32_t kNet = 0;
#endif
    static constexpr uint8_t kReadBytes = 96;
    static constexpr uint32_t kMaxDelayMs = 30u * 60000u;
    explicit ForegroundHost(uint32_t session) : id_(session) {}
    ForegroundHost(const ForegroundHost&) = delete;
    ForegroundHost& operator=(const ForegroundHost&) = delete;
    // Consumes the source stream. Its path storage and fs must outlive this run.
    core::Status prepare(Program& app, vfs::MountTable& fs, vfs::VfsReadStream& source, IHttpGet* get = nullptr);
    uint32_t networkGrant() const {
        return get_ ? capabilityBit(get_->origin[4] == 's' ? Capability::kNetHttps : Capability::kNetHttp) : 0;
    }
    const char* origin() const { return get_ ? get_->origin : nullptr; }
    void allowNetwork() { if (current()) grants_ |= networkGrant(); }
    bool bindPackage(vfs::MountTable& fs, vfs::VfsReadStream& source);
    bool hasStorage() const { return owner_ != nullptr; }
    void allowData(uint32_t grant) { if (owner_ && current()) grants_ |= grant & kData; }
    bool current() const;
    void allowTimer() { grants_ |= kTimer; }
    void allowPackage() { if (fs_ && current()) grants_ |= kPackage; }
    void advance(uint32_t nowMs) { now_ = nowMs; }
    bool ready(uint8_t pending) const;
    // One I/O step per slice. poll() only delivers completed responses.
    void step(const core::TaskBudget& budget);
    Session info() const override;
    Code timerAfter(Ticket ticket, const TimerAfter& args) override;
    Code fsStat(Ticket ticket, const FsStat& args) override;
    Code fsRead(Ticket ticket, const FsRead& args) override;
    Reply poll() override;
    Code cancel(Ticket ticket) override;
    void close() override;

    Code fsList(Ticket, const FsList&) override { return Code::kUnsupported; }
    Code fsWrite(Ticket ticket, const FsWrite& args) override;
#if defined(INKSLIP_INKAPP_JSON)
    Code fsWritePart(Ticket ticket, const FsWritePart& args) override;
#endif
    Code fsMkdir(Ticket, const FsMkdir&) override { return Code::kUnsupported; }
    Code fsMove(Ticket, const FsMove&) override { return Code::kUnsupported; }
    Code fsRemove(Ticket, const FsRemove&) override { return Code::kUnsupported; }
    Code httpRequest(Ticket ticket, const HttpRequest& args) override;

private:
    struct Slot {
        uint32_t sequence = 0;
        uint32_t due = 0;
        Code code = Code::kOk;
    };
    Code check(Ticket t, uint32_t grant) const;
    Code reserve(Ticket t, uint32_t delay);
    Code queueFile(Ticket t, Text path, uint32_t offset, uint32_t length, const FsWrite* write = nullptr);
    enum class Phase : uint8_t { kStat, kRead, kSlot, kLoad, kRoot, kDataDir, kInstall, kPublish, kVerify, kVerifyFailed, kDone, kGet, kStage };
    bool verifying() const { return phase_ == Phase::kVerify || phase_ == Phase::kVerifyFailed; }
    Code stepData(uint32_t budget);
    Code readSlot(const char* path, uint32_t budget);
    Code nextSlot();
    Code applyData();
    Code publishData(char* path, size_t prefix);
    static constexpr uint8_t kRecord = 8 + 128; // sequence, checksum, packed files
    static constexpr uint8_t kName = 30;
    static constexpr uint16_t kScratch = 2 * kRecord + 2 + kName + kReadBytes;
#if defined(INKSLIP_INKAPP_JSON)
    static_assert(kForegroundNameBytes == kName && kForegroundPartBytes == kReadBytes);
    static constexpr uint8_t kPartQuota = kForegroundDataBytes;
    static constexpr uint16_t kPartRecord = 8 + 2 + kName + kPartQuota;
    static constexpr uint16_t kPartScratch = 2 * kPartRecord + 2 + kName + kPartQuota;
    static_assert(kScratch == 400 && kPartScratch == 688);
    uint16_t recordBytes() const { return parts_ ? kPartRecord : kRecord; }
    uint8_t dataQuota() const { return parts_ ? kPartQuota : kReadBytes; }
#else
    static constexpr uint16_t recordBytes() { return kRecord; }
    static constexpr uint8_t dataQuota() { return kReadBytes; }
#endif
    static constexpr uint8_t kSlots = 2;
    Slot slots_[kSlots]{};
    uint32_t id_, now_ = 0, last_ = 0, window_ = 0;
    uint8_t submitted_ = 0, grants_ = 0;
#if defined(INKSLIP_INKAPP_GET)
    uint16_t status_ = 0; // Fill the gap before the pointer so AppRun still fits the decoder slot.
    IHttpGet* get_ = nullptr;
#else
    static constexpr IHttpGet* get_ = nullptr;
#endif
    vfs::MountTable* fs_ = nullptr;
    uint32_t generation_ = 0;
    char* path_ = nullptr;
    Slot* io_ = nullptr; // One file or GET operation, sharing the response buffer.
    uint32_t offset_ = 0, size_ = 0;
    uint8_t partition_ = 0, rootLen_ = 0, length_ = 0, done_ = 0;
    Phase phase_ = Phase::kDone;
    bool directory_ = false;
#if defined(INKSLIP_INKAPP_JSON)
    bool parts_ = false, staged_ = false; // Keep owner_ aligned without growing the decoder slot.
#endif
    uint8_t data_[kReadBytes];
    uint8_t* owner_ = nullptr; // Pinned in Program until close(), followed by version-specific scratch.
    uint16_t ownerLen_ = 0;
    uint8_t dataPartition_ = 0, slot_ = 0, present_ = 0;
    bool writing_ = false, replace_ = false, corrupt_ = false;
};

}  // namespace runtime::inkapp
