#pragma once

#include <cstddef>
#include <cstdint>

namespace vfs {

// Portable MBR/EBR partition-table parser and FAT boot/label inspector (ADR-0009).
// Zero heap, no platform headers; the caller owns the single 512 B sector scratch buffer.
class ISectorReader {
public:
    virtual ~ISectorReader() = default;
    virtual uint32_t sectorCount() const = 0;
    virtual bool readSector(uint32_t lba, uint8_t* dst512) const = 0;
};

enum class PartitionTableKind : uint8_t {
    kNone = 0,
    kSuperfloppy,
    kMbr,
    kGptUnsupported,
};

enum class PartitionFsKind : uint8_t {
    kUnknown = 0,
    kFat12,
    kFat16,
    kFat32,
    kExFat,
};

struct PartitionDescriptor {
    uint8_t number = 0;       // Linux mmcblk0pN number (gaps preserved)
    uint8_t mbrType = 0;
    bool logical = false;
    uint32_t startLba = 0;
    uint32_t sectorCount = 0;
    PartitionFsKind fs = PartitionFsKind::kUnknown;
    uint16_t fsInfoSector = 0;  // FAT32 BPB_FSInfo relative sector (0 if non-FAT32 or invalid)
    char label[20]{};
};

// Four supported data partitions plus the first over-limit descriptor for UI/API reporting.
inline constexpr uint8_t kMaxSupportedPartitions = 4u;
inline constexpr uint8_t kMaxPartitionDescriptors = 5u;

struct PartitionScan {
    PartitionTableKind table = PartitionTableKind::kNone;
    uint8_t count = 0u;
    bool moreBeyondLimit = false;  // additional data partitions exist past the reported entries
    PartitionDescriptor parts[kMaxPartitionDescriptors]{};
};

// Parses MBR primary + extended/EBR logical partitions, or a superfloppy FAT boot sector.
// Only the first four data partitions are FAT-inspected; the fifth is kept as limit-exceeded metadata.
// Returns false on I/O failure; table==kGptUnsupported reports protective-MBR GPT explicitly.
bool scanPartitionTable(const ISectorReader& reader, uint8_t* scratch512, PartitionScan& out);

// Validates a 512-byte FAT32 FSInfo sector and extracts FSI_Free_Count.
// Returns false when signatures are invalid, FSI_Free_Count is unknown (0xFFFFFFFF),
// or the reported count exceeds maxClusters.
bool parseFat32FsInfoFreeClusters(const uint8_t* sector512, uint32_t maxClusters,
                                  uint32_t& outFreeClusters);

// Only FAT-capable profiles can have saved paths with legacy 8.3 names.
#if defined(INKSLIP_UTF8_FILENAMES_ONLY)
inline constexpr bool kLegacyFatNames = false;
#else
inline constexpr bool kLegacyFatNames = true;
#endif

// Decodes a GB2312/CP936 byte string (such as a FAT 8.3 short filename without LFN) into UTF-8.
// Returns true when at least one GB2312 pair was decoded and valid UTF-8 was written to out.
bool decodeGb2312ToUtf8(const char* raw, size_t len, char* out, size_t cap);

}  // namespace vfs
