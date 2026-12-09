#pragma once

namespace wraith::click_sound {
enum class Style {
    Regular,
    Butterfly,
    Jitter
};

void play(Style style, float gap_ms, int index);
}
