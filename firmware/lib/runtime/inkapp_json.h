#pragma once

#include <string_view>
#include "json_extract.h"
#include "status.h"

namespace runtime::inkapp {

// One complete reply, not the INKAPP source document or a stream of file chunks.
// Scan once, including skipped branches and the tail after a match. No recursion.
inline constexpr size_t kJsonInputBytes = 512;  // Program::prepare response ceiling
inline constexpr size_t kJsonDepth = 10;

// Supply 1..kJsonDepth literal UTF-8 keys or, inside arrays, zero-based decimal
// indices without leading zeros. Only duplicate keys on the selected path are
// ambiguous. Reject malformed UTF-8, unpaired surrogates and NUL anywhere.
// Decode strings; preserve other scalars as JSON text. No input is retained.
// out must not overlap json/path. Capacity includes NUL; on failure out is empty
// if writable. Missing path: kNotFound, container: kUnsupported, short output:
// kNoSpace, input/depth limit: kResourceExhausted, malformed JSON: kCorrupted.
core::Result<services::JsonKind> extractJsonField(std::string_view json,
    const std::string_view* path, size_t count, char* out, size_t capacity);

}  // namespace runtime::inkapp
