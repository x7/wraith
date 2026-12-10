#include "../module.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../../jni/world_render.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cmath>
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
    Setting size = make_slider("Size", 8.0f, 4.0f, 20.0f, 1.0f);
    size.suffix = "px";
    Setting range = make_slider("Range", 48.0f, 8.0f, 128.0f, 4.0f);
    range.suffix = "m";
    module.settings.push_back(make_mode("Color", {"Distance", "Team"}));
    module.settings.push_back(radius);
    module.settings.push_back(size);
    module.settings.push_back(range);
    module.settings.push_back(make_toggle("Teammates", true));
    module.update = update;
    module.render = render;

    return module;
}

RegisterModule registration(create);

struct Pointer {
    float angle;
    ImU32 color;
};

enum class Coloring {
    Distance,
    Team
};

constexpr double kDegrees = 180.0 / 3.14159265358979323846;
constexpr float kRadians = 3.14159265f / 180.0f;
constexpr ImU32 kOutline = IM_COL32(0, 0, 0, 160);
constexpr ImU32 kNear = IM_COL32(255, 70, 70, 230);
constexpr ImU32 kFar = IM_COL32(70, 230, 100, 230);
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
Coloring coloring = Coloring::Distance;
float radius = 60.0f;
float size = 8.0f;
float range = 48.0f;
bool teammates = true;

ImU32 team_color(JNIEnv* env, jobject entity) {
    char code = player::team_colour(env, entity);

    if(!code) {
        return kTeamColors[15];
    }

    return kTeamColors[std::isdigit(static_cast<unsigned char>(code)) ? code - '0' : code - 'a' + 10];
}

ImU32 distance_color(double dist) {
    float t = std::clamp(static_cast<float>(dist / range), 0.0f, 1.0f);
    ImVec4 near_color = ImGui::ColorConvertU32ToFloat4(kNear);
    ImVec4 far_color = ImGui::ColorConvertU32ToFloat4(kFar);
    ImVec4 mixed(near_color.x + (far_color.x - near_color.x) * t, near_color.y + (far_color.y - near_color.y) * t,
        near_color.z + (far_color.z - near_color.z) * t, near_color.w);

    return ImGui::ColorConvertFloat4ToU32(mixed);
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

    return teammates || !player::same_team(env, self, entity);
}

void add_pointer(JNIEnv* env, jobject self, jobject entity, const double me[3], float yaw, float partial) {
    double pos[3];

    if(!wanted(env, self, entity) || !world_render::position(env, entity, partial, pos)) {
        return;
    }

    double dx = pos[0] - me[0];
    double dz = pos[2] - me[2];
    double dist = std::sqrt(dx * dx + dz * dz + (pos[1] - me[1]) * (pos[1] - me[1]));

    if(dist > range) {
        return;
    }

    float angle = static_cast<float>(std::atan2(dz, dx) * kDegrees - 90.0) - yaw;
    pointers.push_back({angle, coloring == Coloring::Team ? team_color(env, entity) : distance_color(dist)});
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

void draw_pointers(ImDrawList* draw_list) {
    bool show = active && fresh;
    fresh = false;

    if(!show) {
        return;
    }

    ImVec2 center(ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.5f);

    for(const Pointer& pointer : pointers) {
        ImVec2 dir(std::sin(pointer.angle * kRadians), -std::cos(pointer.angle * kRadians));
        ImVec2 side(-dir.y * size * 0.6f, dir.x * size * 0.6f);
        ImVec2 base(center.x + dir.x * radius, center.y + dir.y * radius);
        ImVec2 tip(base.x + dir.x * size, base.y + dir.y * size);
        ImVec2 left(base.x + side.x, base.y + side.y);
        ImVec2 right(base.x - side.x, base.y - side.y);
        draw_list->AddTriangleFilled(tip, left, right, pointer.color);
        draw_list->AddTriangle(tip, left, right, kOutline, 1.0f);
    }
}

void render(Module&) {
    if(!overlay_live && !covered) {
        draw_pointers(ImGui::GetBackgroundDrawList());
    }
}

void update(JNIEnv* env, Module& module, bool) {
    coloring = static_cast<Coloring>(module.setting("Color")->mode_index);
    radius = module.setting("Radius")->float_val;
    size = module.setting("Size")->float_val;
    range = module.setting("Range")->float_val;
    teammates = module.setting("Teammates")->bool_val;
    active = module.enabled && world_render::ready(env, collect);
    overlay_live = active && world_render::overlay(env, draw_pointers);
    covered = world_render::hud_covered(env);
}
}
}
