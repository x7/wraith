#pragma once

#include <imgui.h>

namespace wraith::esp {
enum class Style {
    Flat,
    Box
};

struct Box {
    double min[3];
    double max[3];
    ImU32 color;
    ImVec2 low;
    ImVec2 high;
    bool shown;
    ImVec2 corner[8];
    bool corner_ok[8];
};

bool to_screen(const double point[3], ImVec2& out);
void side_point(const Box& box, const double cam[3], double offset, double y, double out[3]);
void grow(Box& box, double side, double top);
double distance_to(const Box& box, const double cam[3]);
void project(Box& box, const double cam[3]);
void draw(ImDrawList* draw_list, const Box& box, Style style, bool fill);
}
