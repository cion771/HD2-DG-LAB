#pragma once

#include "config.hpp"

namespace hd2 {

// Opens a fullscreen frozen-desktop snipping overlay (like Windows Snipping Tool / PixPin).
// Drag left mouse button to select a rectangle; right-click or ESC to cancel.
// Returns true and writes virtual-screen coordinates to `out_box` when confirmed.
bool pick_screen_region_interactive(Box& out_box);

} // namespace hd2
