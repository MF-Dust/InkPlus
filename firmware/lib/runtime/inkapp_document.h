#pragma once

#include "interfaces.h"
#include "status.h"

namespace runtime::inkapp {

// INKAPP's JSON subset. Scalars point into the compacted source; containers
// point just past their subtree. Member keys immediately precede their values.
class Document {
public:
    using Id = uint16_t;
    static constexpr Id kSourceBytes = 3072, kNodes = 352;
    static_assert(kSourceBytes < 4096 && kNodes + 1 < 4096, "Offsets must fit 12 bits");
    enum Kind : uint8_t { Missing, String, Integer, Boolean, Object, Array };

    core::Status parse(const core::IReadStream& source);
    Kind kind(Id i) const { return i ? static_cast<Kind>(nodes_[i] >> 12) : Missing; }
    Id offset(Id i) const { return nodes_[i] & 0xfff; }
    Id next(Id i) const { return kind(i) >= Object ? offset(i) : i + 1; }
    const char* text(Id i) const { return kind(i) == String ? pool + offset(i) : ""; }
    int64_t number(Id i) const;
    Id find(Id object, const char* key) const;
    Id count(Id container) const;

    char pool[kSourceBytes + 1];
    Id used = 0;

private:
    static constexpr Id kHints = 32;
    static_assert(kHints < kNodes);
    bool string(char*& p, Id node, const char* raw);
    bool integer(char*& p);
    Id nodes_[kNodes + 1]; // zero is the missing field sentinel
};

}  // namespace runtime::inkapp
