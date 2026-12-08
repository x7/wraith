#pragma once

#include <X11/Xlib.h>

namespace wraith::focus {
bool game_focused(Display* display, Window game_window);
void reset();
}
