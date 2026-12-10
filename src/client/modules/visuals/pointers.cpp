#include "../module.h"
#include "../../gui/gui.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../../jni/world_render.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);
void render(Module& module);

Module create() {
    Module module;
    module.name = "Pointers";
    module.category = "Visuals";
    module.description = "Arrows around your crosshair pointing at nearby players";
    Setting radius = make_slider("Radius", 60.0f, 20.0f, 200.0f, 5.0f);
    radius.suffix = "px";
    Setting size = make_slider("Size", 14.0f, 8.0f, 40.0f, 1.0f);
    size.suffix = "px";
    Setting range = make_slider("Range", 48.0f, 8.0f, 128.0f, 4.0f);
    range.suffix = "m";
    module.settings.push_back(make_mode("Style", {"Triangle", "Arrow"}));
    module.settings.push_back(make_mode("Color", {"Distance", "Team"}));
    module.settings.push_back(radius);
    module.settings.push_back(size);
    module.settings.push_back(range);
    module.settings.push_back(make_toggle("Teammates", true));
    module.settings.push_back(make_toggle("Show Distance", false));
    module.update = update;
    module.render = render;

    return module;
}

RegisterModule registration(create);

struct Pointer {
    float angle;
    float dist;
    ImU32 color;
};

enum class Style {
    Triangle,
    Arrow
};

enum class Coloring {
    Distance,
    Team
};

struct Options {
    Style style = Style::Triangle;
    Coloring coloring = Coloring::Distance;
    float radius = 60.0f;
    float size = 14.0f;
    float range = 48.0f;
    bool teammates = true;
    bool label = false;
};

constexpr double kDegrees = 180.0 / 3.14159265358979323846;
constexpr float kRadians = 3.14159265f / 180.0f;
constexpr ImU32 kOutline = IM_COL32(0, 0, 0, 160);
constexpr ImU32 kShadow = IM_COL32(0, 0, 0, 200);
constexpr ImU32 kLabel = IM_COL32(255, 255, 255, 255);
constexpr float kNotch = 0.4f;
constexpr float kLabelGap = 3.0f;
constexpr ImU32 kTeamColors[16] = {
    IM_COL32(0, 0, 0, 230), IM_COL32(0, 0, 170, 230), IM_COL32(0, 170, 0, 230), IM_COL32(0, 170, 170, 230),
    IM_COL32(170, 0, 0, 230), IM_COL32(170, 0, 170, 230), IM_COL32(255, 170, 0, 230), IM_COL32(170, 170, 170, 230),
    IM_COL32(85, 85, 85, 230), IM_COL32(85, 85, 255, 230), IM_COL32(85, 255, 85, 230), IM_COL32(85, 255, 255, 230),
    IM_COL32(255, 85, 85, 230), IM_COL32(255, 85, 255, 230), IM_COL32(255, 255, 85, 230), IM_COL32(255, 255, 255, 230),
};

std::vector<Pointer> pointers;
bool fresh = false;
bool active = false;
bool overlay_live = false;
bool covered = false;
Options options;

ImU32 team_color(JNIEnv* env, jobject entity) {
    char code = player::team_colour(env, entity);

    if(!code) {
        return kTeamColors[15];
    }

    return kTeamColors[std::isdigit(static_cast<unsigned char>(code)) ? code - '0' : code - 'a' + 10];
}

bool wanted(JNIEnv* env, jobject self, jobject entity) {
    float hp = 0.0f;
    float max_hp = 0.0f;

    if(!entity || env->IsSameObject(entity, self) || player::kind_of(env, entity) != player::Kind::Player) {
        return false;
    }

    if(!player::health(env, entity, hp, max_hp) || hp <= 0.0f) {
        return false;
    }

    return options.teammates || !player::same_team(env, self, entity);
}

void add_pointer(JNIEnv* env, jobject self, jobject entity, const double me[3], float yaw, float partial) {
    double pos[3];

    if(!wanted(env, self, entity) || !world_render::position(env, entity, partial, pos)) {
        return;
    }

    double dx = pos[0] - me[0];
    double dz = pos[2] - me[2];
    double dist = std::sqrt(dx * dx + dz * dz + (pos[1] - me[1]) * (pos[1] - me[1]));

    if(dist > options.range) {
        return;
    }

    float angle = static_cast<float>(std::atan2(dz, dx) * kDegrees - 90.0) - yaw;
    ImU32 color = options.coloring == Coloring::Team ? team_color(env, entity) : distance_color(static_cast<float>(dist));
    pointers.push_back({angle, static_cast<float>(dist), color});
}

void collect(JNIEnv* env, const world_render::View& view) {
    if(!active || !view.through) {
        return;
    }

    pointers.clear();
    jobject self = Game::instance().local_player(env);
    double me[3];
    float yaw = 0.0f;
    float pitch = 0.0f;
    bool placed = self && world_render::position(env, self, view.partial, me) && player::view_angles(env, self, view.partial, yaw, pitch);
    jobject world = placed ? player::world(env) : nullptr;
    jobjectArray all = world ? player::entities(env, world) : nullptr;
    jsize count = all ? env->GetArrayLength(all) : 0;

    for(jsize idx = 0; idx < count; idx++) {
        jobject entity = env->GetObjectArrayElement(all, idx);
        add_pointer(env, self, entity, me, yaw, view.partial);
        jni_util::drop(env, {entity});
    }

    jni_util::drop(env, {all, world, self});
    fresh = true;
}

void draw_triangle(ImDrawList* draw_list, const Pointer& pointer, ImVec2 tip, ImVec2 left, ImVec2 right) {
    draw_list->AddTriangleFilled(tip, left, right, pointer.color);
    draw_list->AddTriangle(tip, left, right, kOutline, 1.0f);
}

void draw_arrow(ImDrawList* draw_list, const Pointer& pointer, ImVec2 tip, ImVec2 left, ImVec2 right, ImVec2 notch) {
    ImVec2 points[4] = {tip, left, notch, right};
    draw_list->AddTriangleFilled(tip, left, notch, pointer.color);
    draw_list->AddTriangleFilled(tip, notch, right, pointer.color);
    draw_list->AddPolyline(points, 4, kOutline, ImDrawFlags_Closed, 1.0f);
}

void draw_label(ImDrawList* draw_list, const Pointer& pointer, ImVec2 tip, ImVec2 dir) {
    ImFont* font = Gui::instance().title_font();

    if(!font) {
        return;
    }

    char buf[16];
    std::snprintf(buf, sizeof(buf), "%.0fm", pointer.dist);
    float text_size = std::max(10.0f, options.size * 1.2f);
    ImVec2 dim = font->CalcTextSizeA(text_size, FLT_MAX, 0.0f, buf);
    float reach = std::max(dim.x, dim.y) * 0.5f + kLabelGap;
    ImVec2 pos(tip.x + dir.x * reach - dim.x * 0.5f, tip.y + dir.y * reach - dim.y * 0.5f);
    draw_list->AddText(font, text_size, ImVec2(pos.x + 1.0f, pos.y + 1.0f), kShadow, buf);
    draw_list->AddText(font, text_size, pos, kLabel, buf);
}

void draw_pointer(ImDrawList* draw_list, const Pointer& pointer, ImVec2 center) {
    float size = options.size;
    ImVec2 dir(std::sin(pointer.angle * kRadians), -std::cos(pointer.angle * kRadians));
    ImVec2 side(-dir.y * size * 0.6f, dir.x * size * 0.6f);
    ImVec2 base(center.x + dir.x * options.radius, center.y + dir.y * options.radius);
    ImVec2 tip(base.x + dir.x * size, base.y + dir.y * size);
    ImVec2 left(base.x + side.x, base.y + side.y);
    ImVec2 right(base.x - side.x, base.y - side.y);
    ImVec2 notch(base.x + dir.x * size * kNotch, base.y + dir.y * size * kNotch);

    if(options.style == Style::Arrow) {
        draw_arrow(draw_list, pointer, tip, left, right, notch);
    }

    if(options.style == Style::Triangle) {
        draw_triangle(draw_list, pointer, tip, left, right);
    }

    if(options.label) {
        draw_label(draw_list, pointer, tip, dir);
    }
}

void draw_pointers(ImDrawList* draw_list) {
    bool show = active && fresh;
    fresh = false;

    if(!show) {
        return;
    }

    ImVec2 center(ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.5f);

    for(const Pointer& pointer : pointers) {
        draw_pointer(draw_list, pointer, center);
    }
}

void render(Module&) {
    if(!overlay_live && !covered) {
        draw_pointers(ImGui::GetBackgroundDrawList());
    }
}

void update(JNIEnv* env, Module& module, bool) {
    options.style = static_cast<Style>(module.setting("Style")->mode_index);
    options.coloring = static_cast<Coloring>(module.setting("Color")->mode_index);
    options.radius = module.setting("Radius")->float_val;
    options.size = module.setting("Size")->float_val;
    options.range = module.setting("Range")->float_val;
    options.teammates = module.setting("Teammates")->bool_val;
    options.label = module.setting("Show Distance")->bool_val;
    active = module.enabled && world_render::ready(env, collect);
    overlay_live = active && world_render::overlay(env, draw_pointers);
    covered = world_render::hud_covered(env);
}
}
}
