#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "types.h"

namespace core {

enum class CommandType : uint8_t {
    kNone = 0,
    kPushApp = 1,
    kPopScreen = 2,
    kGoHome = 3,
    kOpenBook = 4,
    kShowToast = 5,
    kDismissOverlay = 6,
    kSaveConfig = 7,
    kResetConfig = 8,
    kClearCache = 9,
    kEnterTransfer = 10,
    kExitTransfer = 11,
    kSleep = 12,
    kStorageClear = 13,
    kFullRefresh = 14,
    kReboot = 15,
    kReplaceApp = 16,
    kSetUtc = 17,
    kSyncWeather = 18,
    kSelectWifi = 19,
    kSyncTime = 20,
    kApplyConfig = 21,
    kConnectWifi = 22,
    kDisconnectWifi = 23,
    kForgetWifi = 24,
};

struct Command {
    static constexpr size_t kTextCap = 96;

    CommandType type;
    AppId appId;
    SleepReason sleepReason;
    uint16_t arg16;
    union {
        char text[kTextCap];
        uint64_t utcSeconds;
    };

    static Command simple(CommandType t) {
        Command cmd{};
        cmd.type = t;
        return cmd;
    }

    static Command pushApp(AppId id) {
        Command cmd{};
        cmd.type = CommandType::kPushApp;
        cmd.appId = id;
        return cmd;
    }

    static Command replaceApp(AppId id) {
        Command cmd{};
        cmd.type = CommandType::kReplaceApp;
        cmd.appId = id;
        return cmd;
    }

    static Command openBook(const char* vfsPath) {
        Command cmd{};
        cmd.type = CommandType::kOpenBook;
        // Inline paths only. Use pushOpenBook() for paths of arbitrary supported length.
        if (vfsPath && std::strlen(vfsPath) < sizeof(cmd.text)) std::strcpy(cmd.text, vfsPath);
        return cmd;
    }

    static Command toast(const char* message, uint16_t durationMs = 2000u) {
        Command cmd{};
        cmd.type = CommandType::kShowToast;
        cmd.arg16 = durationMs;
        if (message) std::snprintf(cmd.text, sizeof(cmd.text), "%s", message);
        return cmd;
    }

    static Command sleep(SleepReason reason) {
        Command cmd{};
        cmd.type = CommandType::kSleep;
        cmd.sleepReason = reason;
        return cmd;
    }

    static Command syncWeather(bool manual) {
        Command cmd = simple(CommandType::kSyncWeather);
        cmd.arg16 = manual ? 1u : 0u;
        return cmd;
    }
};

// Priority classification for bounded CommandQueue overflow policy (ADR-0015).
// Critical state transitions may evict droppable UI hints rather than being silently lost.
constexpr bool isCriticalCommand(CommandType t) {
    switch (t) {
        case CommandType::kSetUtc:
        case CommandType::kSelectWifi:
        case CommandType::kForgetWifi:
        case CommandType::kSleep:
        case CommandType::kExitTransfer:
        case CommandType::kGoHome:
        case CommandType::kSaveConfig:
        case CommandType::kStorageClear:
        case CommandType::kReboot:
        case CommandType::kPopScreen:
            return true;
        default:
            return false;
    }
}

constexpr bool isDroppableCommand(CommandType t) {
    return t == CommandType::kNone ||
           t == CommandType::kShowToast ||
           t == CommandType::kFullRefresh;
}

// Fixed-capacity zero-heap ring buffer for Screen -> AppRuntime commands (ADR-0004, ADR-0015).
// All members default to zero when zero-initialized so static instances stay in .bss.
template <size_t Capacity = 8>
class CommandQueue {
public:
    static_assert(Capacity >= 2, "CommandQueue requires Capacity >= 2");

    bool push(const Command& cmd) {
        if (cmd.type == CommandType::kOpenBook && (!cmd.text[0] || cmd.arg16)) return false;
        return enqueue(cmd);
    }

private:
    bool enqueue(const Command& cmd) {
        if (count_ >= Capacity) {
            ++overflowCount_;
            lastOverflowType_ = cmd.type;
            if (isCriticalCommand(cmd.type) && evictOldestDroppable()) {
                // Evicted a low-priority UI hint so the critical state change is never lost.
            } else {
                return false;
            }
        }
        items_[tail_] = cmd;
        tail_ = (tail_ + 1u) % Capacity;
        ++count_;
        if (count_ > peak_) peak_ = count_;
        return true;
    }

public:
    // Share construction so event handlers do not hold a full Command across I/O.
    bool pushToast(const char* message) { return push(Command::toast(message)); }
    bool pushSimple(CommandType type) { return push(Command::simple(type)); }
    bool pushApp(AppId id) { return push(Command::pushApp(id)); }
    bool pushSleep(SleepReason reason) { return push(Command::sleep(reason)); }
    static constexpr size_t kOpenBookPathCap = 240;

    bool pushOpenBook(const char* vfsPath) {
        if (!vfsPath || !vfsPath[0]) return false;
        const size_t len = std::strlen(vfsPath);
        if (len < Command::kTextCap) return push(Command::openBook(vfsPath));
        if (len >= kOpenBookPathCap || pathPending_) return false;
        Command cmd{};
        cmd.type = CommandType::kOpenBook;
        cmd.arg16 = 1u;
        if (!enqueue(cmd)) return false;
        pathPending_ = true;
        std::memcpy(openBookPath_, vfsPath, len + 1u);
        return true;
    }

    // Borrowed by AppRuntime for this synchronous dispatch, until the next long open.
    const char* bookPath(const Command& cmd) const { return cmd.arg16 ? openBookPath_ : cmd.text; }

    bool pop(Command& out) {
        if (count_ == 0u) return false;
        out = items_[head_];
        if (out.type == CommandType::kOpenBook && out.arg16) pathPending_ = false;
        head_ = (head_ + 1u) % Capacity;
        --count_;
        return true;
    }

    void clear() {
        pathPending_ = false;
        head_ = 0u;
        tail_ = 0u;
        count_ = 0u;
    }

    bool empty() const { return count_ == 0u; }
    bool full() const { return count_ >= Capacity; }
    size_t peak() const { return peak_; }
    size_t size() const { return count_; }
    uint32_t overflowCount() const { return overflowCount_; }
    CommandType lastOverflowType() const { return lastOverflowType_; }
    void resetOverflowStats() {
        overflowCount_ = 0u;
        lastOverflowType_ = CommandType::kNone;
    }
    static constexpr size_t capacity() { return Capacity; }

private:
    bool evictOldestDroppable() {
        for (size_t i = 0; i < count_; ++i) {
            const size_t slot = (head_ + i) % Capacity;
            if (isDroppableCommand(items_[slot].type)) {
                // Shift subsequent elements left by 1 to preserve FIFO order of remaining items.
                for (size_t j = i; j + 1u < count_; ++j) {
                    items_[(head_ + j) % Capacity] = items_[(head_ + j + 1u) % Capacity];
                }
                tail_ = (head_ + count_ - 1u) % Capacity;
                --count_;
                return true;
            }
        }
        return false;
    }

    Command items_[Capacity];
    char openBookPath_[kOpenBookPathCap];
    size_t head_;
    size_t tail_;
    size_t count_;
    size_t peak_ = 0;
    uint32_t overflowCount_;
    CommandType lastOverflowType_;
    bool pathPending_ = false;
};

}  // namespace core
