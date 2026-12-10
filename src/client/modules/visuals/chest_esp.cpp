#include "../module.h"
#include "../../core/log.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../../jni/world_render.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>
#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool);

Module create() {
    Module module;
    module.name = "Chest ESP";
    module.category = "Visuals";
    module.description = "Highlights chests and ender chests through walls";
    Setting range = make_slider("Range", 64.0f, 16.0f, 128.0f, 16.0f);
    range.suffix = "m";
    Setting thickness = make_slider("Thickness", 2.0f, 1.0f, 5.0f, 0.5f);
    thickness.suffix = "px";
    module.settings.push_back(range);
    module.settings.push_back(thickness);
    module.update = update;

    return module;
}

RegisterModule registration(create);

struct Box {
    double min[3];
    double max[3];
    int kind;
};

enum Kind {
    Chest,
    Ender
};

using Clock = std::chrono::steady_clock;

constexpr float kColors[][3] = {{1.0f, 0.67f, 0.0f}, {0.6f, 0.25f, 1.0f}};
constexpr float kAlpha = 0.9f;
constexpr double kLow[3] = {0.0625, 0.0, 0.0625};
constexpr double kHigh[3] = {0.9375, 0.875, 0.9375};
constexpr int kNeighbours = 4;
constexpr auto kRefresh = std::chrono::milliseconds(250);

jvmtiEnv* jvmti = nullptr;
jmethodID to_array = nullptr;
std::vector<jfieldID> lists;
std::vector<jclass> others;
jclass chest_class = nullptr;
jclass tile_base = nullptr;
jclass ender_class = nullptr;
bool ender_learned = false;
jmethodID distance = nullptr;
jfieldID neighbour_fids[kNeighbours] = {};
jfieldID list_fid = nullptr;
std::vector<Box> boxes;
std::mutex boxes_mutex;
Clock::time_point last_refresh;
bool active = false;
float range = 64.0f;
float thickness = 2.0f;

void draw(JNIEnv*, const world_render::View& view) {
    if(!active) {
        return;
    }

    std::lock_guard<std::mutex> lock(boxes_mutex);
    world_render::begin_lines(view.through, thickness);

    for(const Box& box : boxes) {
        double min[3];
        double max[3];

        for(int i = 0; i < 3; i++) {
            min[i] = box.min[i] - view.cam[i];
            max[i] = box.max[i] - view.cam[i];
        }

        world_render::color(kColors[box.kind], kAlpha);
        world_render::box(min, max);
    }

    world_render::end_lines();
}

jmethodID distance_in(jclass cls) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, cls)) {
        if(!(method.mods & jni_util::kStatic) && method.sig == "(DDD)D") {
            return method.id;
        }
    }

    return nullptr;
}

jclass tile_of(JNIEnv* env, jclass cls) {
    jclass found = nullptr;
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        distance = distance_in(current);
        found = distance ? static_cast<jclass>(env->NewLocalRef(current)) : nullptr;

        return found != nullptr;
    });

    return found;
}

bool chest_shaped(JNIEnv* env, jclass cls) {
    std::vector<jfieldID> found = jni_util::fields_of_type(env, cls, "L" + jni_util::class_name(jvmti, cls) + ";");

    if(found.size() != kNeighbours) {
        return false;
    }

    std::copy(found.begin(), found.end(), neighbour_fids);

    return true;
}

bool learn_chest(JNIEnv* env, jclass cls) {
    bool known = std::any_of(others.begin(), others.end(), [&](jclass other) {
        return env->IsSameObject(other, cls);
    });

    if(known) {
        return false;
    }

    jclass tile = chest_shaped(env, cls) ? tile_of(env, cls) : nullptr;

    if(!tile) {
        others.push_back(static_cast<jclass>(env->NewGlobalRef(cls)));

        return false;
    }

    chest_class = static_cast<jclass>(env->NewGlobalRef(cls));
    tile_base = static_cast<jclass>(env->NewGlobalRef(tile));
    env->DeleteLocalRef(tile);

    return true;
}

jclass object_type(JNIEnv* env, jclass owner, const std::string& sig) {
    bool game = sig.size() > 2 && sig[0] == 'L' && sig.rfind("Ljava/", 0) != 0;

    return game ? jni_util::load_class(env, owner, sig.substr(1, sig.size() - 2)) : nullptr;
}

bool lid_shaped(jclass cls) {
    std::vector<jni_util::FieldInfo> fields = jni_util::fields_of(jvmti, cls);
    auto count = [&](const char* sig) {
        return std::count_if(fields.begin(), fields.end(), [&](const jni_util::FieldInfo& field) {
            return field.sig == sig;
        });
    };

    return count("F") == 2 && count("I") == 2;
}

bool ender_in(JNIEnv* env, jclass holder) {
    for(const jni_util::FieldInfo& field : jni_util::fields_of(jvmti, holder)) {
        jclass type = object_type(env, holder, field.sig);
        bool tile = type && env->IsAssignableFrom(type, tile_base) && !env->IsSameObject(type, tile_base);
        bool found = tile && !env->IsSameObject(type, chest_class) && lid_shaped(type);
        ender_class = found ? static_cast<jclass>(env->NewGlobalRef(type)) : nullptr;
        jni_util::drop(env, {type});

        if(found) {
            return true;
        }
    }

    return false;
}

bool ender_from(JNIEnv* env, jclass cls) {
    for(const jni_util::FieldInfo& field : jni_util::fields_of(jvmti, cls)) {
        jclass holder = object_type(env, cls, field.sig);
        bool found = holder && ender_in(env, holder);
        jni_util::drop(env, {holder});

        if(found) {
            return true;
        }
    }

    return false;
}

void learn_ender(JNIEnv* env, jobject player) {
    if(ender_learned) {
        return;
    }

    ender_learned = true;
    jclass cls = env->GetObjectClass(player);
    bool found = false;
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        found = ender_from(env, current);

        return found;
    });
    env->DeleteLocalRef(cls);
    wraith_log << "[Wraith] Chest ESP: ender=" << (found ? jni_util::class_name(jvmti, ender_class) : "none") << std::endl;
}

bool is_chest(JNIEnv* env, jobject item) {
    if(!item || chest_class) {
        return item && env->IsInstanceOf(item, chest_class);
    }

    jclass cls = env->GetObjectClass(item);
    bool found = learn_chest(env, cls);
    env->DeleteLocalRef(cls);

    return found;
}

int kind_of(JNIEnv* env, jobject item) {
    if(is_chest(env, item)) {
        return Chest;
    }

    return item && ender_class && env->IsInstanceOf(item, ender_class) ? Ender : -1;
}

jobjectArray list_items(JNIEnv* env, jobject world, jfieldID fid) {
    jobject list = env->GetObjectField(world, fid);
    auto items = list ? static_cast<jobjectArray>(env->CallObjectMethod(list, to_array)) : nullptr;
    jni_util::drop(env, {list});

    return jni_util::clear(env) ? nullptr : items;
}

bool holds_chest(JNIEnv* env, jobjectArray items) {
    jsize len = items ? env->GetArrayLength(items) : 0;
    bool found = false;

    for(jsize idx = 0; idx < len && !found; idx++) {
        jobject item = env->GetObjectArrayElement(items, idx);
        found = is_chest(env, item);
        jni_util::drop(env, {item});
    }

    return found;
}

void learn_lists(JNIEnv* env, jobject world) {
    jvmti = jni_util::jvmti(env);
    jclass list_class = env->FindClass("java/util/List");
    to_array = jni_util::method_id(env, list_class, "toArray", "()[Ljava/lang/Object;");
    jclass cls = env->GetObjectClass(world);
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        std::vector<jfieldID> found = jni_util::fields_of_type(env, current, "Ljava/util/List;");
        lists.insert(lists.end(), found.begin(), found.end());

        return false;
    });
    jni_util::drop(env, {cls, list_class});
}

bool learn(JNIEnv* env, jobject world) {
    if(list_fid) {
        return true;
    }

    if(lists.empty()) {
        learn_lists(env, world);
    }

    for(jfieldID fid : lists) {
        jobjectArray items = list_items(env, world, fid);
        bool found = holds_chest(env, items);
        jni_util::drop(env, {items});

        if(found) {
            list_fid = fid;
            wraith_log << "[Wraith] Chest ESP: chest=" << jni_util::class_name(jvmti, chest_class) << std::endl;

            return true;
        }
    }

    return false;
}

double locate(JNIEnv* env, jobject chest, const double base[3], int out[3]) {
    double center = env->CallDoubleMethod(chest, distance, base[0], base[1], base[2]);

    for(int i = 0; i < 3; i++) {
        double probe[3] = {base[0], base[1], base[2]};
        probe[i] += 1.0;
        double moved = env->CallDoubleMethod(chest, distance, probe[0], probe[1], probe[2]);
        out[i] = static_cast<int>(std::lround((center - moved) / 2.0 + base[i]));
    }

    return center;
}

void grow(Box& box, const int pos[3]) {
    for(int i = 0; i < 3; i++) {
        box.min[i] = std::min(box.min[i], pos[i] + kLow[i]);
        box.max[i] = std::max(box.max[i], pos[i] + kHigh[i]);
    }
}

bool merge_neighbour(JNIEnv* env, jobject chest, jfieldID fid, const double base[3], const int pos[3], Box& box) {
    jobject other = env->GetObjectField(chest, fid);

    if(!other) {
        return true;
    }

    int near[3];
    locate(env, other, base, near);
    env->DeleteLocalRef(other);

    if(std::lexicographical_compare(near, near + 3, pos, pos + 3)) {
        return false;
    }

    grow(box, near);

    return true;
}

void add_chest(JNIEnv* env, jobject chest, int kind, const double base[3], std::vector<Box>& out) {
    int pos[3];

    if(locate(env, chest, base, pos) > static_cast<double>(range) * range) {
        return;
    }

    Box box = {{pos[0] + kLow[0], pos[1] + kLow[1], pos[2] + kLow[2]}, {pos[0] + kHigh[0], pos[1] + kHigh[1], pos[2] + kHigh[2]}, kind};

    for(jfieldID fid : neighbour_fids) {
        if(kind == Chest && !merge_neighbour(env, chest, fid, base, pos, box)) {
            return;
        }
    }

    out.push_back(box);
}

void refresh(JNIEnv* env, jobject world, jobject player) {
    double pos[3];
    world_render::position(env, player, 1.0f, pos);
    double base[3] = {std::floor(pos[0]), std::floor(pos[1]), std::floor(pos[2])};
    jobjectArray items = list_items(env, world, list_fid);
    jsize len = items ? env->GetArrayLength(items) : 0;
    std::vector<Box> found;

    for(jsize idx = 0; idx < len; idx++) {
        jobject item = env->GetObjectArrayElement(items, idx);
        int kind = kind_of(env, item);

        if(kind >= 0) {
            add_chest(env, item, kind, base, found);
        }

        jni_util::drop(env, {item});
    }

    jni_util::drop(env, {items});
    std::lock_guard<std::mutex> lock(boxes_mutex);
    boxes = std::move(found);
}

void update(JNIEnv* env, Module& module, bool) {
    active = module.enabled && world_render::ready(env, draw);
    range = module.setting("Range")->float_val;
    thickness = module.setting("Thickness")->float_val;
    Clock::time_point now = Clock::now();

    if(!active || now - last_refresh < kRefresh) {
        return;
    }

    last_refresh = now;
    jobject world = player::world(env);
    jobject player = world ? Game::instance().local_player(env) : nullptr;

    if(player && learn(env, world)) {
        learn_ender(env, player);
        refresh(env, world, player);
    }

    jni_util::drop(env, {player, world});
}
}
}
