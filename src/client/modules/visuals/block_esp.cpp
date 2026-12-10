#include "../module.h"
#include "../../core/log.h"
#include "../../jni/class_patch.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../../jni/world_render.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <mutex>
#include <utility>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool);

struct Kind {
    const char* name;
    bool on;
    std::vector<int> ids;
    float color[3];
};

const Kind kKinds[] = {
    {"Diamond", true, {56}, {0.36f, 0.93f, 0.96f}},
    {"Gold", true, {14}, {0.99f, 0.93f, 0.29f}},
    {"Iron", false, {15}, {0.85f, 0.69f, 0.58f}},
    {"Emerald", true, {129}, {0.09f, 0.87f, 0.38f}},
    {"Redstone", false, {73, 74}, {1.0f, 0.15f, 0.15f}},
    {"Lapis", false, {21}, {0.15f, 0.4f, 0.95f}},
    {"Coal", false, {16}, {0.35f, 0.35f, 0.35f}},
    {"Chests", true, {54, 130, 146}, {1.0f, 0.67f, 0.0f}},
    {"Spawners", true, {52}, {0.65f, 0.35f, 1.0f}},
};

constexpr size_t kKindCount = std::size(kKinds);

Module create() {
    Module module;
    module.name = "Block ESP";
    module.category = "Visuals";
    module.description = "Highlights ores, chests and spawners through walls";
    Setting range = make_slider("Range", 32.0f, 16.0f, 64.0f, 16.0f);
    range.suffix = "m";
    Setting thickness = make_slider("Thickness", 2.0f, 1.0f, 5.0f, 0.5f);
    thickness.suffix = "px";
    module.settings.push_back(range);
    module.settings.push_back(thickness);

    for(const Kind& kind : kKinds) {
        module.settings.push_back(make_toggle(kind.name, kind.on));
    }

    module.update = update;

    return module;
}

RegisterModule registration(create);

struct Found {
    int x;
    int y;
    int z;
    int kind;
};

constexpr double kGrow = 0.02;
constexpr float kAlpha = 0.9f;
constexpr int kChunksPerUpdate = 4;
constexpr int kSectionSize = 4096;
constexpr int kMaxId = 4096;

using ChunkKey = std::pair<int, int>;

bool learned = false;
jvmtiEnv* jvmti = nullptr;
jobject world_ref = nullptr;
jfieldID sections_fid = nullptr;
jfieldID data_fid = nullptr;
jmethodID get_chunk = nullptr;
bool wide = false;
std::array<int8_t, kMaxId> kind_of;
std::array<bool, kKindCount> shown = {};
std::map<ChunkKey, std::vector<Found>> chunks;
std::mutex chunks_mutex;
int cursor = 0;
bool active = false;
float range = 32.0f;
float thickness = 2.0f;

void build_kinds() {
    kind_of.fill(-1);

    for(size_t k = 0; k < kKindCount; k++) {
        for(int id : kKinds[k].ids) {
            kind_of[id] = static_cast<int8_t>(k);
        }
    }
}

void draw_chunk(const std::vector<Found>& found, const double* cam) {
    double limit = static_cast<double>(range) * range;

    for(const Found& block : found) {
        double dx = block.x - cam[0];
        double dy = block.y - cam[1];
        double dz = block.z - cam[2];

        if(!shown[block.kind] || dx * dx + dy * dy + dz * dz > limit) {
            continue;
        }

        double min[3] = {dx - kGrow, dy - kGrow, dz - kGrow};
        double max[3] = {dx + 1.0 + kGrow, dy + 1.0 + kGrow, dz + 1.0 + kGrow};
        world_render::color(kKinds[block.kind].color, kAlpha);
        world_render::box(min, max);
    }
}

void draw(JNIEnv*, const world_render::View& view) {
    if(!active) {
        return;
    }

    std::lock_guard<std::mutex> lock(chunks_mutex);
    world_render::begin_lines(view.through, thickness);

    for(const auto& entry : chunks) {
        draw_chunk(entry.second, view.cam);
    }

    world_render::end_lines();
}

bool learn_section(JNIEnv* env, jclass cls) {
    int ints = 0;
    std::vector<jni_util::FieldInfo> arrays;

    for(const jni_util::FieldInfo& field : jni_util::fields_of(jvmti, cls)) {
        ints += field.sig == "I" ? 1 : 0;

        if(field.sig == "[C" || field.sig == "[B") {
            arrays.push_back(field);
        }
    }

    if(ints < 3 || arrays.size() != 1) {
        return false;
    }

    data_fid = arrays[0].id;
    wide = arrays[0].sig == "[C";

    return true;
}

bool learn_chunk(JNIEnv* env, jclass cls) {
    for(const jni_util::FieldInfo& field : jni_util::fields_of(jvmti, cls)) {
        if(field.sig.rfind("[L", 0) != 0) {
            continue;
        }

        jclass element = jni_util::load_class(env, cls, field.sig.substr(2, field.sig.size() - 3));
        bool found = element && learn_section(env, element);
        jni_util::drop(env, {element});

        if(found) {
            sections_fid = field.id;

            return true;
        }
    }

    return false;
}

bool shifts(const std::vector<class_patch::Instruction>& code) {
    return std::any_of(code.begin(), code.end(), [](const class_patch::Instruction& ins) {
        return ins.op == 0x7A;
    });
}

bool chunk_getter(JNIEnv* env, jclass cls, const jni_util::MethodInfo& method) {
    bool shaped = method.sig.rfind("(II)L", 0) == 0 && !(method.mods & jni_util::kNoBody);

    if(!shaped || shifts(class_patch::live_code(jvmti, cls, method.id))) {
        return false;
    }

    jclass chunk = jni_util::load_class(env, cls, method.sig.substr(5, method.sig.size() - 6));
    bool found = chunk && learn_chunk(env, chunk);
    jni_util::drop(env, {chunk});
    get_chunk = found ? method.id : nullptr;

    return found;
}

bool world_class(JNIEnv* env, jclass start) {
    bool found = false;
    jni_util::walk_hierarchy(env, start, [&](jclass cls) {
        for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, cls)) {
            found = found || chunk_getter(env, cls, method);
        }

        return found;
    });

    return found;
}

bool learn(JNIEnv* env) {
    if(learned) {
        return get_chunk != nullptr;
    }

    learned = true;
    jvmti = jni_util::jvmti(env);
    jobject world = player::world(env);
    jclass cls = world ? env->GetObjectClass(world) : nullptr;
    bool found = cls && world_class(env, cls);
    jni_util::drop(env, {cls, world});
    build_kinds();
    wraith_log << "[Wraith] Block ESP: chunks=" << found << " wide=" << wide << std::endl;

    return found;
}

void scan_section(JNIEnv* env, jobject section, int bx, int by, int bz, std::vector<Found>& found) {
    jarray data = static_cast<jarray>(env->GetObjectField(section, data_fid));

    if(!data) {
        return;
    }

    jsize len = std::min(env->GetArrayLength(data), kSectionSize);
    void* raw = env->GetPrimitiveArrayCritical(data, nullptr);

    for(jsize idx = 0; idx < len; idx++) {
        int id = wide ? static_cast<const jchar*>(raw)[idx] >> 4 : static_cast<const uint8_t*>(raw)[idx];
        int kind = kind_of[id];

        if(kind >= 0) {
            found.push_back({bx + (idx & 15), by + (idx >> 8), bz + ((idx >> 4) & 15), kind});
        }
    }

    env->ReleasePrimitiveArrayCritical(data, raw, JNI_ABORT);
    env->DeleteLocalRef(data);
}

std::vector<Found> scan_chunk(JNIEnv* env, jobject world, int cx, int cz) {
    std::vector<Found> found;
    jobject chunk = env->CallObjectMethod(world, get_chunk, cx, cz);
    chunk = jni_util::clear(env) ? nullptr : chunk;
    auto sections = chunk ? static_cast<jobjectArray>(env->GetObjectField(chunk, sections_fid)) : nullptr;
    jsize count = sections ? env->GetArrayLength(sections) : 0;

    for(jsize i = 0; i < count; i++) {
        jobject section = env->GetObjectArrayElement(sections, i);

        if(section) {
            scan_section(env, section, cx * 16, i * 16, cz * 16, found);
        }

        jni_util::drop(env, {section});
    }

    jni_util::drop(env, {sections, chunk});

    return found;
}

void track_world(JNIEnv* env, jobject world) {
    if(world_ref && env->IsSameObject(world_ref, world)) {
        return;
    }

    if(world_ref) {
        env->DeleteGlobalRef(world_ref);
    }

    world_ref = env->NewGlobalRef(world);
    std::lock_guard<std::mutex> lock(chunks_mutex);
    chunks.clear();
}

void prune(int pcx, int pcz, int radius) {
    std::lock_guard<std::mutex> lock(chunks_mutex);

    for(auto it = chunks.begin(); it != chunks.end();) {
        bool far = std::abs(it->first.first - pcx) > radius || std::abs(it->first.second - pcz) > radius;
        it = far ? chunks.erase(it) : std::next(it);
    }
}

void scan_around(JNIEnv* env, jobject world, jobject player) {
    double pos[3];
    world_render::position(env, player, 1.0f, pos);
    int pcx = static_cast<int>(std::floor(pos[0] / 16.0));
    int pcz = static_cast<int>(std::floor(pos[2] / 16.0));
    int radius = static_cast<int>(std::ceil(range / 16.0f));
    int side = radius * 2 + 1;

    for(int n = 0; n < kChunksPerUpdate; n++) {
        int idx = cursor++ % (side * side);
        int cx = pcx - radius + idx % side;
        int cz = pcz - radius + idx / side;
        std::vector<Found> found = scan_chunk(env, world, cx, cz);
        std::lock_guard<std::mutex> lock(chunks_mutex);
        chunks[{cx, cz}] = std::move(found);
    }

    prune(pcx, pcz, radius);
}

void update(JNIEnv* env, Module& module, bool) {
    active = module.enabled && world_render::ready(env, draw) && learn(env);
    range = module.setting("Range")->float_val;
    thickness = module.setting("Thickness")->float_val;

    for(size_t k = 0; k < kKindCount; k++) {
        shown[k] = module.setting(kKinds[k].name)->bool_val;
    }

    jobject world = active ? player::world(env) : nullptr;
    jobject player = world ? Game::instance().local_player(env) : nullptr;

    if(player) {
        track_world(env, world);
        scan_around(env, world, player);
    }

    jni_util::drop(env, {player, world});
}
}
}
