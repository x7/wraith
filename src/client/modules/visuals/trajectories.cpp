#include "../module.h"
#include "../../core/log.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../../jni/world_render.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool);

struct Projectile {
    int id;
    const char* setting;
    bool bow;
};

const Projectile kProjectiles[] = {
    {332, "Snowballs", false},
    {344, "Eggs", false},
    {368, "Ender Pearls", false},
    {261, "Bow", true},
};

constexpr size_t kProjectileCount = std::size(kProjectiles);

Module create() {
    Module module;
    module.name = "Trajectories";
    module.category = "Visuals";
    module.description = "Shows predicted projectile paths and impact blocks";
    Setting thickness = make_slider("Thickness", 1.5f, 1.0f, 5.0f, 0.5f);
    thickness.suffix = "px";
    module.settings.push_back(thickness);

    for(const Projectile& projectile : kProjectiles) {
        module.settings.push_back(make_toggle(projectile.setting, true));
    }

    module.update = update;

    return module;
}

RegisterModule registration(create);

using Point = std::array<double, 3>;

struct Target {
    double min[3];
    double max[3];
    double shown_min[3];
    double shown_max[3];
};

constexpr double kPi = 3.14159265358979323846;
constexpr double kHandTan = 0.7002075382097097;
constexpr double kHandDepth = 0.35;
constexpr double kAimDistance = 40.0;
constexpr double kEyeHeight = 1.62;
constexpr double kSneakDrop = 0.08;
constexpr double kHitGrow = 0.3;
constexpr double kDrag = 0.99;
constexpr int kMaxUse = 72000;
constexpr float kRed[3] = {1.0f, 0.0f, 0.0f};
constexpr float kGreen[3] = {0.0f, 1.0f, 0.14f};

bool learned = false;
jclass vec_class = nullptr;
jmethodID vec_ctor = nullptr;
jmethodID ray_trace = nullptr;
jfieldID hit_vec_fid = nullptr;
jfieldID vec_fids[3] = {};
std::vector<Point> path;
Point block = {};
bool block_hit = false;
Target entity = {};
bool entity_hit = false;
bool active = false;
float thickness = 1.5f;
std::array<bool, kProjectileCount> shown = {};

std::string vec_of(const std::string& sig) {
    size_t end = sig.find(';');

    if(sig.rfind("(L", 0) != 0 || end == std::string::npos) {
        return "";
    }

    std::string vec = sig.substr(2, end - 2);

    return sig.rfind("(L" + vec + ";L" + vec + ";ZZZ)L", 0) == 0 ? vec : "";
}

bool learn_trace(JNIEnv* env, jclass cls, const jni_util::MethodInfo& method) {
    std::string vec = vec_of(method.sig);

    if(vec.empty()) {
        return false;
    }

    size_t start = vec.size() * 2 + 10;
    std::string hit = method.sig.substr(start, method.sig.size() - start - 1);
    jclass vec_local = jni_util::load_class(env, cls, vec);
    jclass hit_local = jni_util::load_class(env, cls, hit);
    vec_class = vec_local ? static_cast<jclass>(env->NewGlobalRef(vec_local)) : nullptr;
    vec_ctor = vec_class ? env->GetMethodID(vec_class, "<init>", "(DDD)V") : nullptr;
    hit_vec_fid = hit_local ? jni_util::field_of_type(env, hit_local, "L" + vec + ";") : nullptr;
    jni_util::clear(env);
    jni_util::drop(env, {hit_local, vec_local});
    ray_trace = vec_ctor && hit_vec_fid && jni_util::map_doubles(env, vec_class, vec_fids, 3) ? method.id : nullptr;

    return ray_trace != nullptr;
}

void learn(JNIEnv* env, jobject world) {
    learned = true;
    bool found = false;
    jclass cls = env->GetObjectClass(world);
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        for(const jni_util::MethodInfo& method : jni_util::methods_of(jni_util::jvmti(env), current)) {
            found = found || learn_trace(env, current, method);
        }

        return found;
    });
    env->DeleteLocalRef(cls);
    wraith_log << "[Wraith] Trajectories: trace=" << found << std::endl;
}

jobject make_vec(JNIEnv* env, const Point& point) {
    return env->NewObject(vec_class, vec_ctor, point[0], point[1], point[2]);
}

bool trace(JNIEnv* env, jobject world, const Point& from, const Point& to, Point& hit) {
    if(!ray_trace) {
        return false;
    }

    jobject start = make_vec(env, from);
    jobject end = make_vec(env, to);
    jobject result = env->CallObjectMethod(world, ray_trace, start, end, JNI_FALSE, JNI_TRUE, JNI_FALSE);
    result = jni_util::clear(env) ? nullptr : result;
    jobject vec = result ? env->GetObjectField(result, hit_vec_fid) : nullptr;

    for(int k = 0; vec && k < 3; k++) {
        hit[k] = env->GetDoubleField(vec, vec_fids[k]);
    }

    jni_util::drop(env, {vec, result, end, start});

    return vec != nullptr;
}

bool segment_hits(const Point& from, const Point& to, const Target& target, double& at) {
    double low = 0.0;
    double high = 1.0;

    for(int k = 0; k < 3; k++) {
        double delta = to[k] - from[k];

        bool flat = std::fabs(delta) < 1e-9;

        if(flat && (from[k] < target.min[k] || from[k] > target.max[k])) {
            return false;
        }

        if(flat) {
            continue;
        }

        double a = (target.min[k] - from[k]) / delta;
        double b = (target.max[k] - from[k]) / delta;
        low = std::max(low, std::min(a, b));
        high = std::min(high, std::max(a, b));
    }

    at = low;

    return low <= high;
}

bool learn_target(JNIEnv* env, jobject other, float partial, Target& target) {
    return player::is_living(env, other) && player::bounds(env, other, target.min, target.max) &&
           world_render::shown_bounds(env, other, partial, target.shown_min, target.shown_max);
}

std::vector<Target> targets(JNIEnv* env, jobject world, jobject self, float partial) {
    std::vector<Target> list;
    jobjectArray all = player::entities(env, world);
    jsize count = all ? env->GetArrayLength(all) : 0;

    for(jsize i = 0; i < count; i++) {
        jobject other = env->GetObjectArrayElement(all, i);
        Target target;

        if(other && !env->IsSameObject(other, self) && learn_target(env, other, partial, target)) {
            list.push_back(target);
        }

        jni_util::drop(env, {other});
    }

    jni_util::drop(env, {all});

    return list;
}

bool hit_entity(const Point& from, const Point& to, const std::vector<Target>& list, Point& at) {
    double best = 2.0;

    for(const Target& target : list) {
        Target grown = target;
        double t = 0.0;

        for(int k = 0; k < 3; k++) {
            grown.min[k] -= kHitGrow;
            grown.max[k] += kHitGrow;
        }

        if(segment_hits(from, to, grown, t) && t < best) {
            best = t;
            entity = target;
        }
    }

    for(int k = 0; k < 3 && best <= 1.0; k++) {
        at[k] = from[k] + (to[k] - from[k]) * best;
    }

    return best <= 1.0;
}

void mark_block(const Point& hit, const Point& motion) {
    double len = std::sqrt(motion[0] * motion[0] + motion[1] * motion[1] + motion[2] * motion[2]);

    for(int k = 0; k < 3; k++) {
        block[k] = std::floor(hit[k] + motion[k] / std::max(len, 1e-6) * 0.001);
    }

    block_hit = true;
}

void simulate(JNIEnv* env, jobject world, jobject self, float partial, Point pos, Point motion, double gravity) {
    std::vector<Target> list = targets(env, world, self, partial);
    double speed = std::sqrt(motion[0] * motion[0] + motion[1] * motion[1] + motion[2] * motion[2]);
    int ticks = speed > 2.0 ? 72 : 48;
    path.push_back(pos);

    for(int tick = 0; tick < ticks && !block_hit && !entity_hit; tick++) {
        Point next = {pos[0] + motion[0], pos[1] + motion[1], pos[2] + motion[2]};
        Point stop = next;
        bool wall = trace(env, world, pos, next, stop);
        entity_hit = hit_entity(pos, stop, list, stop);

        if(wall && !entity_hit) {
            mark_block(stop, motion);
        }

        path.push_back(stop);
        pos = next;

        for(double& axis : motion) {
            axis *= kDrag;
        }

        motion[1] -= gravity;
    }
}

const Projectile* held(JNIEnv* env, jobject self) {
    jobject stack = player::hotbar_stack(env, self, player::held_slot(env, self));
    jobject item = player::item_of(env, stack);
    int id = player::item_id(env, item);
    jni_util::drop(env, {item, stack});

    for(size_t i = 0; i < kProjectileCount; i++) {
        if(kProjectiles[i].id == id && shown[i]) {
            return &kProjectiles[i];
        }
    }

    return nullptr;
}

double launch_speed(JNIEnv* env, jobject self, const Projectile& shot) {
    if(!shot.bow) {
        return 1.5;
    }

    int count = player::use_count(env, self);

    if(count <= 0 || count > kMaxUse) {
        return 0.0;
    }

    double draw = std::clamp((kMaxUse - count) / 20.0, 0.0, 1.0);
    draw = (draw * draw + 2.0 * draw) / 3.0;

    return std::max(0.1, draw * 3.0);
}

Point hand_origin(const Point& eye, const Point& fwd, const Point& right, const Point& up, bool bow) {
    double scale = world_render::tan_half_fov() / kHandTan * kHandDepth;
    double side = (bow ? 0.63 : 0.77) * scale;
    double lift = (bow ? -0.31 : -0.34) * scale;
    Point origin;

    for(int k = 0; k < 3; k++) {
        origin[k] = eye[k] + fwd[k] * kHandDepth + right[k] * side + up[k] * lift;
    }

    return origin;
}

Point body_origin(const Point& feet, const Point& fwd, const Point& right, bool bow) {
    return {feet[0] + right[0] * 0.38 + fwd[0] * 0.15, feet[1] + (bow ? 1.10 : 0.75), feet[2] + right[2] * 0.38 + fwd[2] * 0.15};
}

bool feet_of(JNIEnv* env, jobject self, float partial, Point& feet) {
    double min[3];
    double max[3];

    if(!world_render::shown_bounds(env, self, partial, min, max)) {
        return false;
    }

    feet = {(min[0] + max[0]) * 0.5, min[1], (min[2] + max[2]) * 0.5};

    return true;
}

bool launch(JNIEnv* env, jobject self, const Projectile& shot, float partial, Point& origin, Point& motion) {
    float yaw = 0.0f;
    float pitch = 0.0f;
    Point feet;
    Point cam;
    double speed = launch_speed(env, self, shot);

    if(speed <= 0.0 || !player::view_angles(env, self, partial, yaw, pitch) || !feet_of(env, self, partial, feet) || !world_render::eye(cam.data())) {
        return false;
    }

    double y = yaw * kPi / 180.0;
    double p = pitch * kPi / 180.0;
    Point fwd = {-std::sin(y) * std::cos(p), -std::sin(p), std::cos(y) * std::cos(p)};
    Point right = {-std::cos(y), 0.0, -std::sin(y)};
    Point up = {-std::sin(y) * std::sin(p), std::cos(p), std::cos(y) * std::sin(p)};
    Point eye = {feet[0], feet[1] + kEyeHeight - (player::sneaking(env, self) ? kSneakDrop : 0.0), feet[2]};
    bool third = player::view_mode(env) > 0;
    origin = third ? body_origin(feet, fwd, right, shot.bow) : hand_origin(cam, fwd, right, up, shot.bow);
    Point dir;
    double len = 0.0;

    for(int k = 0; k < 3; k++) {
        dir[k] = eye[k] + fwd[k] * kAimDistance - origin[k];
        len += dir[k] * dir[k];
    }

    len = std::sqrt(len);

    for(int k = 0; k < 3; k++) {
        motion[k] = (len > 1e-4 ? dir[k] / len : fwd[k]) * speed;
    }

    return true;
}

void compute(JNIEnv* env, float partial) {
    path.clear();
    block_hit = false;
    entity_hit = false;
    jobject self = Game::instance().local_player(env);
    jobject world = self ? player::world(env) : nullptr;
    const Projectile* shot = world ? held(env, self) : nullptr;
    Point origin;
    Point motion;

    if(shot && !learned) {
        learn(env, world);
    }

    if(shot && launch(env, self, *shot, partial, origin, motion)) {
        simulate(env, world, self, partial, origin, motion, shot->bow ? 0.05 : 0.03);
    }

    jni_util::drop(env, {world, self});
}

void draw_markers(const double* cam) {
    if(block_hit) {
        double min[3] = {block[0] - cam[0], block[1] - cam[1], block[2] - cam[2]};
        double max[3] = {min[0] + 1.0, min[1] + 1.0, min[2] + 1.0};
        world_render::color(kRed, 1.0f);
        world_render::box(min, max);
    }

    if(entity_hit) {
        double min[3];
        double max[3];

        for(int k = 0; k < 3; k++) {
            min[k] = entity.shown_min[k] - cam[k];
            max[k] = entity.shown_max[k] - cam[k];
        }

        world_render::color(kGreen, 1.0f);
        world_render::box(min, max);
    }
}

void draw(JNIEnv* env, const world_render::View& view) {
    if(!active) {
        return;
    }

    if(view.through) {
        compute(env, view.partial);
    }

    if(path.size() < 2) {
        return;
    }

    world_render::begin_strip(view.through, thickness);
    world_render::color(entity_hit ? kGreen : kRed, 1.0f);

    for(const Point& point : path) {
        world_render::vertex(point[0] - view.cam[0], point[1] - view.cam[1], point[2] - view.cam[2]);
    }

    world_render::end_lines();
    world_render::begin_lines(view.through, thickness);
    draw_markers(view.cam);
    world_render::end_lines();
}

void update(JNIEnv* env, Module& module, bool) {
    active = module.enabled && world_render::ready(env, draw);
    thickness = module.setting("Thickness")->float_val;

    for(size_t i = 0; i < kProjectileCount; i++) {
        shown[i] = module.setting(kProjectiles[i].setting)->bool_val;
    }
}
}
}
