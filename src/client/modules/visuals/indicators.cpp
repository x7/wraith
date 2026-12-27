#include "../module.h"
#include "../../core/log.h"
#include "../../gui/gui.h"
#include "../../jni/class_patch.h"
#include "../../jni/game.h"
#include "../../jni/item_icons.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../../jni/world_render.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);
void render(Module& module);

Module create() {
    Module module;
    module.name = "Indicators";
    module.category = "Visuals";
    module.description = "Warns you about arrows, pearls and fireballs flying at you";
    Setting radius = make_slider("Radius", 40.0f, 20.0f, 200.0f, 5.0f);
    radius.suffix = "px";
    Setting size = make_slider("Size", 14.0f, 8.0f, 40.0f, 1.0f);
    size.suffix = "px";
    Setting range = make_slider("Range", 48.0f, 8.0f, 128.0f, 4.0f);
    range.suffix = "m";
    Setting warn_distance = make_slider("Warn Distance", 2.0f, 0.5f, 8.0f, 0.5f);
    warn_distance.suffix = "m";
    module.settings.push_back(make_mode("Style", {"Triangle", "Arrow"}));
    module.settings.push_back(radius);
    module.settings.push_back(size);
    module.settings.push_back(range);
    module.settings.push_back(warn_distance);
    module.settings.push_back(make_toggle("Arrows", true));
    module.settings.push_back(make_toggle("Pearls", true));
    module.settings.push_back(make_toggle("Fireballs", true));
    module.settings.push_back(make_toggle("Show Icon", true));
    module.settings.push_back(make_toggle("Show Name", false));
    module.settings.push_back(make_toggle("Show Distance", true));
    module.update = update;
    module.render = render;

    return module;
}

RegisterModule registration(create);

enum class Style {
    Triangle,
    Arrow
};

using Point = std::array<double, 3>;

struct Projectile {
    const char* entity_name;
    const char* setting;
    const char* label;
    double gravity;
    double drag;
    const char* icon_names[2];
};

const Projectile kProjectiles[] = {
    {"Arrow", "Arrows", "Arrow", 0.05, 0.99, {"minecraft:items/arrow", "arrow"}},
    {"ThrownEnderpearl", "Pearls", "Pearl", 0.03, 0.99, {"minecraft:items/ender_pearl", "ender_pearl"}},
    {"Fireball", "Fireballs", "Fireball", 0.0, 1.0, {"minecraft:items/fireball", "fireball"}},
    {"SmallFireball", "Fireballs", "Fireball", 0.0, 1.0, {"minecraft:items/fireball", "fireball"}},
};

constexpr size_t kProjectileCount = std::size(kProjectiles);

using Clock = std::chrono::steady_clock;

struct Warning {
    jweak entity;
    Clock::time_point last_seen;
    float bearing;
    float angle;
    float dist;
    float alpha;
    bool own;
    bool threat;
    const Projectile* projectile;
    item_icons::Icon icon;
};

struct Options {
    PointerLook look;
    float range = 48.0f;
    float warn_distance = 2.0f;
    bool show_icon = true;
    bool show_name = false;
    bool show_distance = true;
    std::array<bool, kProjectileCount> shown = {};
};

constexpr double kDegrees = 180.0 / 3.14159265358979323846;
constexpr double kBodyHeight = 0.9;
constexpr double kMinSpeed = 0.05;
constexpr double kMaxSpeed = 10.0;
constexpr int kLookAheadTicks = 60;
constexpr double kSteadyDistance = 1.5;
constexpr double kOwnDistance = 2.5;
constexpr float kTurnSpeed = 18.0f;
constexpr float kFadeInSeconds = 0.08f;
constexpr float kFadeOutSeconds = 0.2f;
constexpr float kRadians = 3.14159265f / 180.0f;
constexpr float kCrosshairGap = 16.0f;
constexpr int kHotbarSlots = 9;

bool learned = false;
jclass entity_list = nullptr;
jmethodID entity_string = nullptr;
std::vector<std::pair<jclass, const Projectile*>> known_classes;
std::vector<Warning> warnings;
Clock::time_point last_collect;
bool fresh = false;
bool active = false;
bool overlay_live = false;
bool covered = false;
Options options;

void learn_lookup(JNIEnv* env, jclass base, const std::vector<class_patch::Instruction>& code, const std::string& desc) {
    for(const class_patch::Instruction& ins : code) {
        if(ins.op != 0xB8 || ins.desc != desc) {
            continue;
        }

        jclass owner = jni_util::load_class(env, base, ins.owner);
        entity_string = owner ? env->GetStaticMethodID(owner, ins.name.c_str(), desc.c_str()) : nullptr;
        jni_util::clear(env);
        entity_list = entity_string ? static_cast<jclass>(env->NewGlobalRef(owner)) : nullptr;
        jni_util::drop(env, {owner});

        return;
    }
}

void learn(JNIEnv* env, jobject entity) {
    learned = true;
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    jclass base = jni_util::base_class(env, entity);
    std::string desc = "(L" + jni_util::class_name(jvmti, base) + ";)Ljava/lang/String;";

    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, base)) {
        if(entity_list) {
            break;
        }

        if(method.sig == "()Ljava/lang/String;" && !(method.mods & jni_util::kNoBody)) {
            learn_lookup(env, base, class_patch::live_code(jvmti, base, method.id), desc);
        }
    }

    env->DeleteLocalRef(base);
    wraith_log << "[Wraith] Indicators: lookup=" << (entity_list != nullptr) << std::endl;
}

const Projectile* projectile_named(const std::string& name) {
    for(const Projectile& projectile : kProjectiles) {
        if(name == projectile.entity_name) {
            return &projectile;
        }
    }

    return nullptr;
}

const Projectile* projectile_of(JNIEnv* env, jobject entity) {
    jclass cls = env->GetObjectClass(entity);
    auto known = std::find_if(known_classes.begin(), known_classes.end(), [&](const std::pair<jclass, const Projectile*>& entry) {
        return env->IsSameObject(entry.first, cls);
    });

    if(known != known_classes.end()) {
        env->DeleteLocalRef(cls);

        return known->second;
    }

    jobject name = env->CallStaticObjectMethod(entity_list, entity_string, entity);
    std::string text = jni_util::clear(env) ? "" : jni_util::to_string(env, name);
    const Projectile* projectile = projectile_named(text);
    known_classes.push_back({static_cast<jclass>(env->NewGlobalRef(cls)), projectile});
    jni_util::drop(env, {name, cls});

    return projectile;
}

double heading_to(const Point& motion, const Point& from, const Point& target) {
    return motion[0] * (target[0] - from[0]) + motion[1] * (target[1] - from[1]) + motion[2] * (target[2] - from[2]);
}

bool incoming(Point pos, Point motion, const Projectile& projectile, const Point& body) {
    Point level = {body[0], pos[1], body[2]};

    if(heading_to(motion, pos, body) <= 0.0 && heading_to(motion, pos, level) <= 0.0) {
        return false;
    }

    double limit = options.warn_distance * options.warn_distance;

    for(int tick = 0; tick < kLookAheadTicks; tick++) {
        double step = motion[0] * motion[0] + motion[2] * motion[2];
        double along = motion[0] * (body[0] - pos[0]) + motion[2] * (body[2] - pos[2]);
        double t = std::clamp(along / std::max(step, 1e-9), 0.0, 1.0);
        double dx = pos[0] + motion[0] * t - body[0];
        double dy = std::min(pos[1] + std::max(motion[1], 0.0) - body[1], 0.0);
        double dz = pos[2] + motion[2] * t - body[2];

        if(dx * dx + dy * dy + dz * dz <= limit) {
            return true;
        }

        for(int k = 0; k < 3; k++) {
            pos[k] += motion[k];
            motion[k] *= projectile.drag;
        }

        motion[1] -= projectile.gravity;
    }

    return false;
}

void track(JNIEnv* env, jobject entity, const Point& feet, float partial, float frame_seconds) {
    const Projectile* projectile = projectile_of(env, entity);
    size_t idx = projectile ? static_cast<size_t>(projectile - kProjectiles) : 0;
    Point prev;
    Point pos;
    Point shown;

    if(!projectile || !options.shown[idx] || !world_render::position(env, entity, 0.0f, prev.data()) || !world_render::position(env, entity, 1.0f, pos.data())) {
        return;
    }

    world_render::position(env, entity, partial, shown.data());
    Point motion = {pos[0] - prev[0], pos[1] - prev[1], pos[2] - prev[2]};
    Point body = {feet[0], feet[1] + kBodyHeight, feet[2]};
    double dx = shown[0] - body[0];
    double dy = shown[1] - body[1];
    double dz = shown[2] - body[2];
    double flat_dist = std::sqrt(dx * dx + dz * dz);
    double dist = std::sqrt(flat_dist * flat_dist + dy * dy);
    double speed = std::hypot(motion[0], motion[1], motion[2]);

    if(speed < kMinSpeed || speed > kMaxSpeed) {
        return;
    }

    float bearing = static_cast<float>(std::atan2(dz, dx) * kDegrees - 90.0);
    auto warning = std::find_if(warnings.begin(), warnings.end(), [&](const Warning& entry) {
        return env->IsSameObject(entry.entity, entity);
    });

    if(warning == warnings.end()) {
        bool own = std::hypot(prev[0] - body[0], prev[1] - body[1], prev[2] - body[2]) < kOwnDistance;
        item_icons::Icon icon = options.show_icon ? item_icons::named(env, projectile->icon_names) : item_icons::Icon{};
        warnings.push_back({env->NewWeakGlobalRef(entity), last_collect, bearing, 0.0f, 0.0f, 0.0f, own, false, projectile, icon});
        warning = warnings.end() - 1;
    }

    warning->last_seen = last_collect;
    warning->dist = static_cast<float>(dist);
    warning->own = warning->own && dist < kOwnDistance;
    warning->threat = warning->threat || (!warning->own && dist <= options.range && incoming(pos, motion, *projectile, body));

    if(flat_dist > kSteadyDistance) {
        warning->bearing += std::remainder(bearing - warning->bearing, 360.0f) * (1.0f - std::exp(-kTurnSpeed * frame_seconds));
    }
}

void collect(JNIEnv* env, const world_render::View& view) {
    if(!active || !view.through) {
        return;
    }

    Clock::time_point now = Clock::now();
    float frame_seconds = std::chrono::duration<float>(now - last_collect).count();
    last_collect = now;
    jobject self = Game::instance().local_player(env);

    if(self && !learned) {
        learn(env, self);
    }

    for(int slot = 0; self && options.show_icon && !item_icons::learned() && slot < kHotbarSlots; slot++) {
        jobject stack = player::hotbar_stack(env, self, slot);
        item_icons::learn(env, stack);
        jni_util::drop(env, {stack});
    }

    item_icons::refresh(env);

    Point feet;
    float yaw = 0.0f;
    float pitch = 0.0f;
    bool placed = self && entity_string && world_render::position(env, self, view.partial, feet.data()) && player::view_angles(env, self, view.partial, yaw, pitch);
    jobject world = placed ? player::world(env) : nullptr;
    jobjectArray all = world ? player::entities(env, world) : nullptr;
    jsize count = all ? env->GetArrayLength(all) : 0;

    for(jsize idx = 0; idx < count; idx++) {
        jobject entity = env->GetObjectArrayElement(all, idx);

        if(entity && !env->IsSameObject(entity, self)) {
            track(env, entity, feet, view.partial, frame_seconds);
        }

        jni_util::drop(env, {entity});
    }

    jni_util::drop(env, {all, world, self});

    for(Warning& warning : warnings) {
        bool visible = warning.threat && warning.last_seen == now && warning.dist <= options.range;
        float step = visible ? frame_seconds / kFadeInSeconds : -frame_seconds / kFadeOutSeconds;
        warning.alpha = std::clamp(warning.alpha + step, 0.0f, 1.0f);
        warning.angle = warning.bearing - yaw;
    }

    warnings.erase(std::remove_if(warnings.begin(), warnings.end(), [&](const Warning& warning) {
        bool gone = warning.alpha <= 0.0f && warning.last_seen != now;

        if(gone) {
            env->DeleteWeakGlobalRef(warning.entity);
        }

        return gone;
    }), warnings.end());
    fresh = true;
}

void draw_warning(ImDrawList* draw_list, const Warning& warning) {
    ImU32 color = distance_color(warning.dist);
    float size = options.look.size;
    float text_size = std::max(15.0f, std::round(size * 0.68f));
    ImFont* font = text_size > 17.0f ? Gui::instance().title_font() : Gui::instance().bold_font();
    bool show_name = font && options.show_name;
    bool show_distance = font && options.show_distance;
    bool labelled = show_name || show_distance;

    if(!warning.icon.valid && !labelled) {
        draw_pointer(draw_list, options.look, warning.angle, color, nullptr);

        return;
    }

    float padding = std::max(3.0f, std::round(size * 0.16f));
    float gap = std::round(text_size * 0.42f);
    float slot = warning.icon.valid ? std::max(20.0f, std::round(size * 1.25f)) : 0.0f;
    float bar_height = show_distance ? std::max(2.0f, std::round(size * 0.1f)) : 0.0f;
    float bar_space = show_distance ? padding + bar_height : 0.0f;
    std::string distance = show_distance ? std::to_string(static_cast<int>(std::round(warning.dist))) + "m" : "";
    float name_width = show_name ? std::ceil(font->CalcTextSizeA(text_size, FLT_MAX, 0.0f, warning.projectile->label).x) : 0.0f;
    float distance_width = show_distance ? std::ceil(font->CalcTextSizeA(text_size, FLT_MAX, 0.0f, distance.c_str()).x) : 0.0f;
    float text_width = name_width + (show_name && show_distance ? gap : 0.0f) + std::max(distance_width, show_distance ? text_size * 2.0f : 0.0f);
    float text_start = padding + slot + (labelled ? gap : 0.0f);
    float width = std::ceil(text_start + text_width + (labelled ? gap + padding : padding));
    float height = std::max(slot, labelled ? text_size + bar_space : 0.0f) + padding * 2.0f;
    float rounding = std::round(height * 0.18f);
    ImVec2 direction(std::sin(warning.angle * kRadians), -std::cos(warning.angle * kRadians));
    ImVec2 screen = ImGui::GetIO().DisplaySize;
    float horizontal = std::max(std::abs(direction.x), 0.001f);
    float vertical = std::max(std::abs(direction.y), 0.001f);
    float clearance = std::min((width * 0.5f + kCrosshairGap) / horizontal, (height * 0.5f + kCrosshairGap) / vertical);
    float radius = std::max(options.look.radius, clearance);
    ImVec2 start(std::round(screen.x * 0.5f + direction.x * radius - width * 0.5f),
        std::round(screen.y * 0.5f + direction.y * radius - height * 0.5f));
    ImVec2 end(start.x + width, start.y + height);
    float middle = start.y + height * 0.5f;

    draw_shadow(draw_list, start, end, rounding, padding, 0.32f);
    int first_vertex = draw_list->VtxBuffer.Size;
    draw_list->AddRectFilled(start, end, with_alpha(theme::sidebar, 0.94f), rounding);
    ImVec2 fade_end(start.x + std::min(width, height * 1.6f), start.y);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(draw_list, first_vertex, draw_list->VtxBuffer.Size, start, fade_end,
        mix(theme::panel, color, 0.22f), theme::sidebar);
    draw_list->AddRect(start, end, with_alpha(theme::text, 0.18f), rounding);

    if(warning.icon.valid) {
        ImVec2 corner(start.x + padding, std::round(middle - slot * 0.5f));
        item_icons::draw(draw_list, warning.icon, corner, slot, 1.0f);
    }

    float text_left = start.x + text_start;
    float text_top = std::round(middle - (text_size + bar_space) * 0.5f);

    if(show_name) {
        draw_list->AddText(font, text_size, ImVec2(text_left, text_top), theme::text, warning.projectile->label);
    }

    if(show_distance) {
        float distance_left = show_name ? text_width - distance_width : (text_width - distance_width) * 0.5f;
        draw_list->AddText(font, text_size, ImVec2(std::round(text_left + distance_left), text_top), color, distance.c_str());

        int segments = show_name ? 10 : 5;
        float spacing = std::max(1.0f, std::round(size * 0.05f));
        float step = (text_width + spacing) / segments;
        float bar_top = text_top + text_size + padding;
        float proximity = 1.0f - std::clamp(warning.dist / options.range, 0.0f, 1.0f);
        int filled = std::max(1, static_cast<int>(std::ceil(proximity * segments)));

        for(int segment = 0; segment < segments; segment++) {
            float left = std::round(text_left + segment * step);
            float right = std::round(text_left + (segment + 1) * step - spacing);
            draw_list->AddRectFilled(ImVec2(left, bar_top), ImVec2(right, bar_top + bar_height), segment < filled ? color : theme::border_hi, bar_height * 0.25f);
        }
    }

    PointerLook pointer = options.look;
    pointer.size = std::max(11.0f, std::round(size * 0.52f));
    float half_base = pointer.size * 0.6f;
    float side_exit = (width * 0.5f + padding + vertical * half_base) / horizontal;
    float top_exit = (height * 0.5f + padding + horizontal * half_base) / vertical;
    pointer.radius = radius + std::min(side_exit, top_exit);
    draw_pointer(draw_list, pointer, warning.angle, color, nullptr);
}

void draw_warnings(ImDrawList* draw_list) {
    bool show = active && fresh;
    fresh = false;

    if(!show) {
        return;
    }

    std::sort(warnings.begin(), warnings.end(), [](const Warning& left, const Warning& right) {
        return left.dist > right.dist;
    });

    for(const Warning& warning : warnings) {
        if(warning.alpha <= 0.0f) {
            continue;
        }

        int first_vertex = draw_list->VtxBuffer.Size;
        draw_warning(draw_list, warning);

        for(int vertex = first_vertex; vertex < draw_list->VtxBuffer.Size; vertex++) {
            ImU32& color = draw_list->VtxBuffer[vertex].col;
            color = with_alpha(color, warning.alpha);
        }
    }
}

void render(Module&) {
    if(!overlay_live && !covered) {
        draw_warnings(ImGui::GetBackgroundDrawList());
    }
}

void update(JNIEnv* env, Module& module, bool) {
    options.look.arrow = static_cast<Style>(module.setting("Style")->mode_index) == Style::Arrow;
    options.look.radius = module.setting("Radius")->float_val;
    options.look.size = module.setting("Size")->float_val;
    options.range = module.setting("Range")->float_val;
    options.warn_distance = module.setting("Warn Distance")->float_val;
    options.show_icon = module.setting("Show Icon")->bool_val;
    options.show_name = module.setting("Show Name")->bool_val;
    options.show_distance = module.setting("Show Distance")->bool_val;

    for(size_t i = 0; i < kProjectileCount; i++) {
        options.shown[i] = module.setting(kProjectiles[i].setting)->bool_val;
    }

    active = module.enabled && world_render::ready(env, collect);
    overlay_live = active && world_render::overlay(env, draw_warnings);
    covered = world_render::hud_covered(env);
}
}
}
