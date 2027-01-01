#pragma once

#include "events.h"
#include "interfaces.h"
#include "status.h"

namespace runtime {

// INKAPP 1 (docs/inkapp.md). The stream is borrowed only during load().
class SdProgram {
public:
    static constexpr size_t kMaxBytes = 2048;
    static constexpr size_t kMaxText = 96;
    using Line = char[kMaxText + 4];  // Replace one {n} by up to six bytes, plus NUL.
    enum class Effect : uint8_t { kNone, kRedraw, kExit };

    core::Status load(const core::IReadStream& source);
    Effect handle(core::Action action);
    uint8_t lineCount() const { return page_ ? pages_[page_ - 1].count : 0; }
    void formatLine(uint8_t index, Line& out) const;

private:
    static constexpr uint8_t kMaxPages = 16;
    static constexpr uint8_t kMaxLines = 4;
    static constexpr uint8_t kMaxInstructions = 64;
    enum class Op : uint8_t { kSet, kAdd, kGoto, kIfEq, kExit };
    struct Instruction {
        core::Action key;
        Op op;
        int16_t value;
        uint8_t target;
        uint16_t sourceLine;
    };
    struct Page {
        uint16_t lines[kMaxLines];  // Offsets into the validated, NUL-separated source.
        uint8_t count, begin, end;
    };
    static bool parseInstruction(const char* key, char* args, Instruction& ins);

    char source_[kMaxBytes + 1];
    Page pages_[kMaxPages];
    Instruction code_[kMaxInstructions];
    uint8_t page_ = 0;  // 1-based; zero until the whole file has passed validation.
    int16_t value_ = 0;
};

}  // namespace runtime
