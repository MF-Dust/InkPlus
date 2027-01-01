#include "sd_program.h"
#include "progmem.h"
#include "utf8.h"

#include <cstdio>
#include <cstring>

namespace runtime {
namespace {

const char* word(char*& rest) {
    const char* token = rest;
    while (*rest && *rest != ' ') ++rest;
    if (*rest) *rest++ = '\0';
    while (*rest == ' ') ++rest;
    return token;
}

bool number(const char* token, int16_t& result) {
    const bool negative = *token == '-';
    if (negative) ++token;
    if (!*token) return false;
    int32_t n = 0;
    for (; *token; ++token) {
        if (*token < '0' || *token > '9') return false;
        n = n * 10 + (*token - '0');
        if (n > (negative ? 32768 : 32767)) return false;
    }
    result = static_cast<int16_t>(negative ? -n : n);
    return true;
}

}  // namespace

bool SdProgram::parseInstruction(const char* key, char* args, Instruction& ins) {
    if (!INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("prev"))) ins.key = core::Action::kPrev;
    else if (!INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("next"))) ins.key = core::Action::kNext;
    else if (!INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("ok"))) ins.key = core::Action::kConfirm;
    else return false;

    const char* op = word(args);
    if (!INKSLIP_PGM_STRCMP(op, INKSLIP_PSTR("set"))) ins.op = Op::kSet;
    else if (!INKSLIP_PGM_STRCMP(op, INKSLIP_PSTR("add"))) ins.op = Op::kAdd;
    else if (!INKSLIP_PGM_STRCMP(op, INKSLIP_PSTR("goto"))) ins.op = Op::kGoto;
    else if (!INKSLIP_PGM_STRCMP(op, INKSLIP_PSTR("ifeq"))) ins.op = Op::kIfEq;
    else if (!INKSLIP_PGM_STRCMP(op, INKSLIP_PSTR("exit"))) ins.op = Op::kExit;
    else return false;

    if (ins.op == Op::kSet || ins.op == Op::kAdd || ins.op == Op::kIfEq) {
        if (!number(word(args), ins.value)) return false;
    }
    if (ins.op == Op::kGoto || ins.op == Op::kIfEq) {
        int16_t target;
        if (!number(word(args), target) || target < 1 || target > kMaxPages) return false;
        ins.target = static_cast<uint8_t>(target);
    }
    return !*args;
}

core::Status SdProgram::load(const core::IReadStream& source) {
    using core::ErrorCode;
    using core::Status;
    page_ = 0;
    const uint32_t size = source.size();
    if (size > kMaxBytes) return Status::Fail(ErrorCode::kResourceExhausted);
    auto* bytes = reinterpret_cast<uint8_t*>(source_);
    if (!source.readExact(0, bytes, size)) return Status::Fail(ErrorCode::kIoError);
    source_[size] = '\0';
    if (!gfx::isValidUtf8(source_, size)) return Status::Fail(ErrorCode::kCorrupted);
    for (uint32_t i = 0; i < size; ++i) {
        const uint8_t c = bytes[i];
        if (c == '\n' || (c == '\r' && bytes[i + 1] == '\n')) continue;
        if (c < 32 || c == 127) return Status::Fail(ErrorCode::kCorrupted);
    }

    uint8_t pages = 0, count = 0;
    uint16_t line = 0;
    char* cursor = source_ + (gfx::hasUtf8Bom(bytes, size) ? 3 : 0);
    while (*cursor) {
        ++line;
        char* args = cursor;
        while (*cursor && *cursor != '\n') ++cursor;
        if (*cursor) {
            if (cursor > args && cursor[-1] == '\r') cursor[-1] = '\0';
            *cursor++ = '\0';
        }
        if (line == 1) {
            if (INKSLIP_PGM_STRCMP(args, INKSLIP_PSTR("INKAPP 1")))
                return Status::Fail(ErrorCode::kUnsupported, line);
            continue;
        }
        if (!*args || *args == '#') continue;
        const char* key = word(args);
        const bool start = !INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("page"));
        if (start) {
            if (pages == kMaxPages) return Status::Fail(ErrorCode::kResourceExhausted, line);
            pages_[pages++] = {{}, 0, count, count};
        }
        if (!pages) return Status::Fail(ErrorCode::kCorrupted, line);
        auto& page = pages_[pages - 1];
        if (start || !INKSLIP_PGM_STRCMP(key, INKSLIP_PSTR("text"))) {
            if (page.count == kMaxLines || std::strlen(args) > kMaxText)
                return Status::Fail(ErrorCode::kResourceExhausted, line);
            const char* slot = INKSLIP_PGM_STRSTR(args, INKSLIP_PSTR("{n}"));
            if (!*args || (slot && INKSLIP_PGM_STRSTR(slot + 3, INKSLIP_PSTR("{n}"))))
                return Status::Fail(ErrorCode::kCorrupted, line);
            page.lines[page.count++] = static_cast<uint16_t>(args - source_);
        } else {
            if (count == kMaxInstructions) return Status::Fail(ErrorCode::kResourceExhausted, line);
            auto& ins = code_[count];
            ins = {};
            ins.sourceLine = line;
            if (!parseInstruction(key, args, ins)) return Status::Fail(ErrorCode::kCorrupted, line);
            page.end = ++count;
        }
    }
    if (!pages) return Status::Fail(ErrorCode::kCorrupted);
    for (uint8_t i = 0; i < count; ++i) {
        if (code_[i].target > pages) return Status::Fail(ErrorCode::kCorrupted, code_[i].sourceLine);
    }
    value_ = 0;
    page_ = 1;
    return Status::Ok();
}

SdProgram::Effect SdProgram::handle(core::Action action) {
    if (!page_) return Effect::kNone;
    const auto& page = pages_[page_ - 1];
    const int16_t before = value_;
    for (uint8_t i = page.begin; i < page.end; ++i) {
        const auto& ins = code_[i];
        if (ins.key != action) continue;
        switch (ins.op) {
            case Op::kSet: value_ = ins.value; break;
            case Op::kAdd: {
                const int32_t sum = static_cast<int32_t>(value_) + ins.value;
                value_ = sum < INT16_MIN ? INT16_MIN : sum > INT16_MAX ? INT16_MAX : static_cast<int16_t>(sum);
                break;
            }
            case Op::kIfEq:
                if (value_ != ins.value) break;
                [[fallthrough]];
            case Op::kGoto:
                // A jump ends this event, even when the destination is the current page.
                page_ = ins.target;
                return Effect::kRedraw;
            case Op::kExit: return Effect::kExit;
        }
    }
    return before == value_ ? Effect::kNone : Effect::kRedraw;
}

void SdProgram::formatLine(uint8_t index, Line& out) const {
    if (index >= lineCount()) {
        out[0] = '\0';
        return;
    }
    const char* text = source_ + pages_[page_ - 1].lines[index];
    const char* slot = INKSLIP_PGM_STRSTR(text, INKSLIP_PSTR("{n}"));
    if (!slot) {
        std::strcpy(out, text);  // Bounded by kMaxText at load time.
        return;
    }
    INKSLIP_SNPRINTF_P(out, sizeof(out), INKSLIP_PSTR("%.*s%d%s"),
                       static_cast<int>(slot - text), text, static_cast<int>(value_), slot + 3);
}

}  // namespace runtime
