#include "config_store.h"
#include "progmem.h"
#include "fhs_paths.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace services {

bool updateFileReferences(Config& cfg, const char* from, const char* to) {
    if (!from || !from[0]) return false;
    auto update = [from, to](char* path, size_t cap) {
        if (!path[0] || !vfs::pathHasPrefix(path, from)) return false;
        const char* suffix = path + std::strlen(from);
        const size_t n = to ? std::strlen(to) : 0u;
        if (n && n + std::strlen(suffix) < cap) {
            std::memmove(path + n, suffix, std::strlen(suffix) + 1u);
            std::memcpy(path, to, n);
        } else {
            path[0] = '\0';
        }
        return true;
    };
    bool changed = update(cfg.lastBookPath, sizeof(cfg.lastBookPath));
    if (changed && !cfg.lastBookPath[0]) cfg.lastBookOffset = 0u;
    changed |= update(cfg.readingFontPath, sizeof(cfg.readingFontPath));
    changed |= update(cfg.uiFontPath, sizeof(cfg.uiFontPath));
    return changed;
}

namespace {

inline void fnv1aUpdate(uint32_t& hash, const uint8_t* data, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        hash ^= data[i];
        hash *= 16777619u;
    }
}

inline void fnv1aUpdateStr(uint32_t& hash, const char* s) {
    fnv1aUpdate(hash, reinterpret_cast<const uint8_t*>(s), std::strlen(s));
}

// Allocate the parser's line and chunk buffers only after the filesystem
// lookup has returned. Keep that separation under ESP8266 LTO.
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
bool parseConfigFile(const vfs::MountTable& vfs, const char* path, uint32_t size,
                     Config* out, uint32_t* checksum) {
    if (out) configInitDefaults(*out, false);

    // Stack-safe streaming parser: 128 B chunk buffer + 256 B line buffer (each <= 256 B).
    // Larger chunks halve LittleFS open/seek/read cycles compared with 64 B reads.
    uint8_t chunk[128];
    char line[256];
    static_assert(sizeof("lastBookPath=") + sizeof(Config::lastBookPath) <= sizeof(line));
    size_t lineLen = 0;
    bool lineOverflow = false;
    bool sawVersion = false;
    bool sawCrc = false;
    uint32_t expectedCrc = 0;
    uint32_t computedCrc = 2166136261u;

    auto processLine = [&]() -> bool {
        if (lineOverflow || sawCrc) return false;
        while (lineLen > 0u && (line[lineLen - 1u] == '\r' || line[lineLen - 1u] == '\n')) {
            --lineLen;
        }
        line[lineLen] = '\0';
        if (lineLen == 0u) return true;

        if (std::strncmp(line, "# version=", 10) == 0) {
            char* end = nullptr;
            const unsigned long ver = std::strtoul(line + 10, &end, 10);
            // v2..v4 -> v5 migration: defaults fill new fields, legacy keys map to renamed fields.
            if (sawVersion || *end ||
                (ver < 2u || ver > kConfigSchemaVersion)) return false;
            sawVersion = true;
            fnv1aUpdateStr(computedCrc, line);
            const uint8_t nl = '\n';
            fnv1aUpdate(computedCrc, &nl, 1u);
            return true;
        }
        if (std::strncmp(line, "# crc=", 6) == 0) {
            char* end = nullptr;
            const unsigned long crc = std::strtoul(line + 6, &end, 16);
            if (std::strlen(line + 6) != 8u || !end || end == line + 6 || *end != '\0') return false;
            expectedCrc = static_cast<uint32_t>(crc);
            sawCrc = true;
            return true;
        }
        if (line[0] == '#') {
            return true;
        }

        // Data line contributes to running CRC before parsing.
        fnv1aUpdateStr(computedCrc, line);
        const uint8_t nl = '\n';
        fnv1aUpdate(computedCrc, &nl, 1u);

        char* eq = std::strchr(line, '=');
        if (!eq || eq == line) return true;  // Ignore malformed non-key line gracefully
        *eq = '\0';
        const char* key = line;
        const char* val = eq + 1;
        size_t idx = findConfigField(key);
        if (idx >= configFieldCount()) idx = findLegacyConfigField(key);
        return idx >= configFieldCount() || configParseField(out, idx, val);
    };

    uint32_t offset = 0;
    while (offset < size) {
        const size_t got = vfs.readAt(path, offset, chunk, sizeof(chunk));
        if (got == 0u) return false;
        offset += static_cast<uint32_t>(got);

        for (size_t i = 0; i < got; ++i) {
            const char ch = static_cast<char>(chunk[i]);
            if (ch == '\0') return false;
            if (ch == '\n') {
                if (!processLine()) return false;
                lineLen = 0;
                lineOverflow = false;
            } else if (lineLen + 1u < sizeof(line)) {
                line[lineLen++] = ch;
            } else {
                lineOverflow = true;
            }
        }
    }

    if (lineLen > 0u) {
        if (!processLine()) return false;
    }

    if (checksum) *checksum = computedCrc;
    return sawVersion && sawCrc && (computedCrc == expectedCrc);
}

bool loadSingleFile(const vfs::MountTable& vfs, const char* path, Config* out, uint32_t* checksum = nullptr) {
    const core::VfsStat st = vfs.stat(path);
    if (!st.exists || st.isDir || st.size == 0u) return false;
    return parseConfigFile(vfs, path, st.size, out, checksum);
}

bool writeText(core::IStreamWriter* w, uint32_t* crc, const char* s) {
    const size_t len = std::strlen(s);
    if (len == 0u) return true;
    const auto* bytes = reinterpret_cast<const uint8_t*>(s);
    if (!w->write(bytes, len)) return false;
    if (crc) fnv1aUpdate(*crc, bytes, len);
    return true;
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
bool writeTempConfig(vfs::MountTable& vfs, const char* tmpPath, const Config& cfg, uint32_t& outCrc) {
    core::IStreamWriter* writer = vfs.openWriteStream(tmpPath);
    if (!writer) return false;

    uint32_t crc = 2166136261u;
    // Single reusable 240 B value buffer keeps ESP8266 stack usage <= 256 B (ADR-0011).
    char buf[sizeof(Config::lastBookPath)];
    INKSLIP_SNPRINTF_P(buf, sizeof(buf), INKSLIP_PSTR("# version=%u\n"), static_cast<unsigned>(kConfigSchemaVersion));
    if (!writeText(writer, &crc, buf)) {
        writer->abort();
        return false;
    }

    char idBuf[24];
    const size_t count = configFieldCount();
    for (size_t i = 0; i < count; ++i) {
        const ConfigFieldMeta meta = configFieldAt(i);
        if (!configFormatField(cfg, i, buf, sizeof(buf))) {
            writer->abort();
            return false;
        }
        if (!writeText(writer, &crc, configFieldId(meta, idBuf, sizeof(idBuf))) ||
            !writeText(writer, &crc, "=") ||
            !writeText(writer, &crc, buf) ||
            !writeText(writer, &crc, "\n")) {
            writer->abort();
            return false;
        }
    }

    INKSLIP_SNPRINTF_P(buf, sizeof(buf), INKSLIP_PSTR("# crc=%08lx\n"), static_cast<unsigned long>(crc));
    if (!writeText(writer, nullptr, buf) || !writer->commit()) {
        writer->abort();
        return false;
    }
    outCrc = crc;
    return true;
}

}  // namespace

bool ConfigStore::load(const vfs::MountTable& vfs, Config& out) {
    if (loadSingleFile(vfs, vfs::kConfigPath, &out)) {
        return true;
    }
    if (loadSingleFile(vfs, vfs::kConfigBackupPath, &out)) {
        return true;
    }
    configInitDefaults(out, false);
    return false;
}

bool ConfigStore::save(vfs::MountTable& vfs, const Config& cfg) {
    uint32_t crc = 0;
    if (!writeTempConfig(vfs, vfs::kConfigTmpPath, cfg, crc)) {
        return false;
    }

    // Check the closed file before touching either durable copy. Never rotate
    // a corrupt primary over the last valid backup. LittleFS rename replaces atomically.
    uint32_t stored = 0;
    if (!loadSingleFile(vfs, vfs::kConfigTmpPath, nullptr, &stored) || stored != crc ||
        (loadSingleFile(vfs, vfs::kConfigPath, nullptr) &&
         !vfs.rename(vfs::kConfigPath, vfs::kConfigBackupPath))) {
        vfs.remove(vfs::kConfigTmpPath);
        return false;
    }
    if (!vfs.rename(vfs::kConfigTmpPath, vfs::kConfigPath)) {
        vfs.remove(vfs::kConfigTmpPath);
        return false;
    }
    return true;
}

}  // namespace services
