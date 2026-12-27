#pragma once

#include "canvas.h"
#include "interfaces.h"
#include "status.h"

namespace gfx {

// Stream a bounded Windows BMP directly into a Canvas for StandbyScreen.
// No decoded frame is retained and the source is never modified. The caller
// keeps the Canvas and IReadStream alive for the duration of the call.
core::Status renderBmpWallpaper(Canvas& canvas, const core::IReadStream& source,
                                core::Rect area);

}  // namespace gfx
