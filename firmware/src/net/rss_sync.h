#pragma once

#include <cstdint>

namespace runtime { class WorkArena; }
namespace services { struct Config; }
namespace vfs { class MountTable; }

namespace net {

// Called from loop() only. True while the short-lived RSS STA owns the radio.
bool tickRssSync(runtime::WorkArena& arena, vfs::MountTable& fs, const services::Config& cfg,
                 uint32_t nowMs);
void stopRssSync();

}  // namespace net
