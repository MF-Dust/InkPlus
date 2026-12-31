#pragma once

#include "boards/board_select.h"
#include "drivers/bus_manager.h"
#include "interfaces.h"
#include "mount_table.h"

namespace drivers {

// MicroSD multi-partition manager mounted at /mnt/mmcblk0pN (ADR-0009).
// Parses MBR/EBR/superfloppy tables, lazily caches at most two FAT volumes, and
// guards every SPI access with RAII BusGuard(bus_, BusMode::kSpiSd).
class VfsSd final : public core::ISdStorage {
public:
    explicit VfsSd(BusManager& bus);
    ~VfsSd();
    VfsSd(const VfsSd&) = delete;
    VfsSd& operator=(const VfsSd&) = delete;

    // Registers policy only. The bus and bound mount table must outlive this driver.
    bool configure(vfs::MountTable& vfs, bool enabled, uint32_t maxFreqHz, bool readOnly = true);
    bool end();
    // Closes short-lived cached read handles at the end of a render/loop iteration.
    void finishReads();

    uint32_t maxReadUs() const;
    uint32_t mountHz() const;
    bool isMounted() const;
    bool isReadOnly() const;
    void retryPendingAbort();

    // core::ISdStorage
    core::SdTableState tableState() const override;
    uint8_t partitionCount() const override;
    bool partitionAt(uint8_t index, core::PartitionInfo& out) const override;
    bool anyMounted() const override;
    void refresh() override;
    void refreshStorageStats() override;
    void setReadOnly(bool readOnly) override;

private:
#if defined(FIRMWARE_TARGET_ESP8266)
    struct Impl;
    BusManager& bus_;
    vfs::MountTable* vfs_ = nullptr;
    Impl* impl_ = nullptr;
    uint32_t maxFreqHz_ = 0u;
    bool probePending_ = false;
#endif
    bool readOnly_ = true;
};

}  // namespace drivers
