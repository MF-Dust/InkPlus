#pragma once

#include <cstdint>
#include <cstring>
#include "font_format.h"
#include "mount_table.h"
#include "status.h"
#include "types.h"

namespace services {

// Streaming validator and atomic installer for External Font (.rfnt) resource packages (ADR-0018).
// Uses <= 256 B stack buffers, zero heap, and preserves fallback fonts on any write/CRC failure.
class ResourcePackageValidator {
public:
    static constexpr uint32_t kDefaultFreeReserveBytes = 4096u;

    static core::Status checkUploadSpace(const vfs::MountTable& vfs, const char* mountPrefix,
                                         uint32_t payloadBytes,
                                         uint32_t reserveBytes = kDefaultFreeReserveBytes) {
        if (!mountPrefix || payloadBytes == 0u) {
            return core::Status::Fail(core::ErrorCode::kInvalidArgument);
        }
        const core::StorageStats st = vfs.storageStats(mountPrefix);
        if (!st.mounted) return core::Status::Fail(core::ErrorCode::kNotFound);
        if (st.readOnly) return core::Status::Fail(core::ErrorCode::kUnsupported);
        if (st.totalBytes < st.usedBytes) return core::Status::Fail(core::ErrorCode::kIoError);
        const uint64_t freeBytes = st.totalBytes - st.usedBytes;
        const uint64_t need = static_cast<uint64_t>(payloadBytes) + static_cast<uint64_t>(reserveBytes);
        if (freeBytes < need) {
            return core::Status::Fail(core::ErrorCode::kNoSpace);
        }
        return core::Status::Ok();
    }

    static core::Status validateRfntFile(const vfs::MountTable& vfs, const char* vfsPath,
                                         uint32_t expectedSize = 0u, uint32_t expectedCrc = 0u);

    // Validate staging file BEFORE activating at targetPath; discards corrupt staging and
    // preserves any existing working target font (or Emergency Font fallback).
    static core::Status installValidatedFont(vfs::MountTable& vfs, const char* stagingPath,
                                             const char* targetPath,
                                             uint32_t expectedSize = 0u, uint32_t expectedCrc = 0u) {
        if (!stagingPath || !targetPath) {
            return core::Status::Fail(core::ErrorCode::kInvalidArgument);
        }
        const core::Status st = validateRfntFile(vfs, stagingPath, expectedSize, expectedCrc);
        if (!st.ok()) {
            (void)vfs.remove(stagingPath);
            return st;
        }
        if (!vfs.rename(stagingPath, targetPath)) {
            (void)vfs.remove(stagingPath);
            return core::Status::Fail(core::ErrorCode::kIoError);
        }
        return core::Status::Ok();
    }
};

}  // namespace services
