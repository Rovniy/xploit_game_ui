#pragma once

#include "render/DisplayList.h"

#include <vector>

namespace xgu {

// Skia compiles a shader when something needs it for the first time, on the thread
// that paints, and one takes some 10 ms: the first window with a blur or a gradient
// stops the game for longer than a frame. These are frames that need the shaders of
// the usual effects, to be drawn where nobody sees them while the game loads.
//
// Each is a small page that goes through the style engine, layout and the painter.
// A shader depends on how something is drawn, so drawing "a gradient" in some other
// way would compile another one.
//
// Runtime thread.
std::vector<render::DisplayList> recordWarmUpFrames();

// How many frames that gives.
int warmUpFrameCount();

} // namespace xgu
