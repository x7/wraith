#include "esp_box.h"
#include "../../gui/gui.h"
#include "../../jni/world_render.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <vector>

namespace wraith::esp {
namespace {
constexpr float kFill = 0.15f;
constexpr float kLine = 1.0f;

void project_corners(Box& box) {
    for(int corner = 0; corner < 8; corner++) {
        double point[3] = {corner & 1 ? box.max[0] : box.min[0], corner & 2 ? box.max[1] : box.min[1], corner & 4 ? box.max[2] : box.min[2]};
        box.corner_ok[corner] = to_screen(point, box.corner[corner]);
    }
}

bool screen_rect(Box& box, const double cam[3]) {
    double half = (box.max[0] - box.min[0]) * 0.5;
    box.low = ImVec2(FLT_MAX, FLT_MAX);
    box.high = ImVec2(-FLT_MAX, -FLT_MAX);

    for(int idx = 0; idx < 4; idx++) {
        double point[3];
        ImVec2 at;
        side_point(box, cam, idx & 1 ? half : -half, idx & 2 ? box.max[1] : box.min[1], point);

        if(!to_screen(point, at)) {
            return false;
        }

        box.low = ImVec2(std::min(box.low.x, at.x), std::min(box.low.y, at.y));
        box.high = ImVec2(std::max(box.high.x, at.x), std::max(box.high.y, at.y));
    }

    box.low = ImVec2(std::round(box.low.x), std::round(box.low.y));
    box.high = ImVec2(std::round(box.high.x), std::round(box.high.y));

    return true;
}

float turn(ImVec2 a, ImVec2 b, ImVec2 c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

void half_hull(const std::vector<ImVec2>& points, std::vector<ImVec2>& out) {
    size_t base = out.size();

    for(const ImVec2& point : points) {
        while(out.size() >= base + 2 && turn(out[out.size() - 2], out.back(), point) <= 0.0f) {
            out.pop_back();
        }

        out.push_back(point);
    }

    out.pop_back();
}

std::vector<ImVec2> hull(const Box& box) {
    std::vector<ImVec2> points(box.corner, box.corner + 8);
    std::vector<ImVec2> out;
    std::sort(points.begin(), points.end(), [](ImVec2 a, ImVec2 b) {
        return a.x < b.x || (a.x == b.x && a.y < b.y);
    });

    half_hull(points, out);
    std::reverse(points.begin(), points.end());
    half_hull(points, out);

    return out;
}

void fill_box(ImDrawList* draw_list, const Box& box) {
    bool all = std::all_of(box.corner_ok, box.corner_ok + 8, [](bool ok) {
        return ok;
    });

    if(!all) {
        return;
    }

    std::vector<ImVec2> shape = hull(box);
    draw_list->AddConvexPolyFilled(shape.data(), static_cast<int>(shape.size()), with_alpha(box.color, kFill));
}

void draw_flat(ImDrawList* draw_list, const Box& box, bool fill) {
    if(!box.shown) {
        return;
    }

    if(fill) {
        draw_list->AddRectFilled(box.low, box.high, with_alpha(box.color, kFill));
    }

    draw_list->AddRect(box.low, box.high, box.color, 0.0f, 0, kLine);
}

void draw_cube(ImDrawList* draw_list, const Box& box, bool fill) {
    if(fill) {
        fill_box(draw_list, box);
    }

    for(const auto& edge : world_render::kBoxEdges) {
        if(box.corner_ok[edge[0]] && box.corner_ok[edge[1]]) {
            draw_list->AddLine(box.corner[edge[0]], box.corner[edge[1]], box.color, kLine);
        }
    }
}
}

bool to_screen(const double point[3], ImVec2& out) {
    ImVec2 display = ImGui::GetIO().DisplaySize;
    float x = 0.0f;
    float y = 0.0f;

    if(!world_render::project(point, x, y)) {
        return false;
    }

    out = ImVec2(x * display.x, y * display.y);

    return true;
}

void side_point(const Box& box, const double cam[3], double offset, double y, double out[3]) {
    double mid_x = (box.min[0] + box.max[0]) * 0.5;
    double mid_z = (box.min[2] + box.max[2]) * 0.5;
    double dx = mid_x - cam[0];
    double dz = mid_z - cam[2];
    double len = std::max(std::sqrt(dx * dx + dz * dz), 0.001);
    out[0] = mid_x + dz / len * offset;
    out[1] = y;
    out[2] = mid_z - dx / len * offset;
}

void grow(Box& box, double side, double top) {
    box.min[0] -= side;
    box.min[2] -= side;
    box.max[0] += side;
    box.max[2] += side;
    box.max[1] += top;
}

double distance_to(const Box& box, const double cam[3]) {
    double sum = 0.0;

    for(int k = 0; k < 3; k++) {
        double gap = (box.min[k] + box.max[k]) * 0.5 - cam[k];
        sum += gap * gap;
    }

    return std::sqrt(sum);
}

void project(Box& box, const double cam[3]) {
    project_corners(box);
    box.shown = screen_rect(box, cam);
}

void draw(ImDrawList* draw_list, const Box& box, Style style, bool fill) {
    if(style == Style::Box) {
        draw_cube(draw_list, box, fill);
        return;
    }

    draw_flat(draw_list, box, fill);
}
}
