#pragma once

#include <cstdint>
#include <cstring>
#include "interfaces.h"
#include "record_store.h"

namespace services {

// Offline bistable MemoSlip displayed on StandbyScreen during zero-power deep sleep (GLOSSARY: MemoSlip).
// Stored at /var/state/memo.bin via dual-copy VfsRecordStore.
struct MemoSlip {
    static constexpr uint32_t kMagic = 0x4D454D4Fu;  // "MEMO"
    static constexpr uint16_t kVersion = 2u;

    char title[40];
    char body[240];
    char qrPayload[96];

    bool hasData() const {
        return title[0] != '\0' || body[0] != '\0' || qrPayload[0] != '\0';
    }

    void clear() {
        std::memset(this, 0, sizeof(*this));
    }
};

class MemoSlipStore {
public:
#pragma pack(push, 1)
    struct Record {
        uint32_t magic;
        uint16_t version;
        uint16_t reserved;
        MemoSlip slip;
        uint32_t checksum;
    };
#pragma pack(pop)

    // TransferMode and StandbyScreen can decode directly into a single owned record.
    static bool loadRecord(const core::IRecordStore& store, Record& rec) {
        auto decode = [&](size_t got) {
            if (got != sizeof(rec) || rec.magic != MemoSlip::kMagic ||
                rec.version != MemoSlip::kVersion) {
                return false;
            }
            const uint32_t expected = core::checksum32(
                reinterpret_cast<const uint8_t*>(&rec), sizeof(rec) - sizeof(rec.checksum));
            return rec.checksum == expected;
        };
        if (!vfs::loadWithBackup(store, reinterpret_cast<uint8_t*>(&rec), sizeof(rec), decode)) {
            rec = {};
            return false;
        }
        terminate(rec.slip);
        return true;
    }

    static bool saveRecord(core::IRecordStore& store, Record& rec) {
        rec.magic = MemoSlip::kMagic;
        rec.version = MemoSlip::kVersion;
        rec.reserved = 0u;
        terminate(rec.slip);
        rec.checksum = core::checksum32(
            reinterpret_cast<const uint8_t*>(&rec), sizeof(rec) - sizeof(rec.checksum));
        return store.replace(reinterpret_cast<const uint8_t*>(&rec), sizeof(rec));
    }

    static bool load(const core::IRecordStore& store, MemoSlip& out) {
        Record rec{};
        const bool ok = loadRecord(store, rec);
        out = rec.slip;
        return ok;
    }

    static bool save(core::IRecordStore& store, const MemoSlip& slip) {
        Record rec{};
        rec.slip = slip;
        return saveRecord(store, rec);
    }

private:
    static void terminate(MemoSlip& slip) {
        slip.title[sizeof(slip.title) - 1] = '\0';
        slip.body[sizeof(slip.body) - 1] = '\0';
        slip.qrPayload[sizeof(slip.qrPayload) - 1] = '\0';
    }
};

}  // namespace services
