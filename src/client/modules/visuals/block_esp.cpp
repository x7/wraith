#include "../module.h"
#include "../../core/gl.h"
#include "../../core/log.h"
#include "../../jni/class_patch.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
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

enum class State {
    Unknown,
    Ready,
    Unavailable
};

struct Found {
    int x;
    int y;
    int z;
    int kind;
};

struct Gl {
    void (*push_attrib)(unsigned) = nullptr;
    void (*pop_attrib)() = nullptr;
    void (*enable)(unsigned) = nullptr;
    void (*disable)(unsigned) = nullptr;
    void (*begin)(unsigned) = nullptr;
    void (*end)() = nullptr;
    void (*vertex)(double, double, double) = nullptr;
    void (*color)(float, float, float, float) = nullptr;
    void (*line_width)(float) = nullptr;
    void (*blend_func)(unsigned, unsigned) = nullptr;
    void (*get_integer)(unsigned, int*) = nullptr;
    void (*active_texture)(unsigned) = nullptr;
    void (*depth_mask)(unsigned char) = nullptr;
};

struct Hook {
    jclass cls = nullptr;
    std::string method;
    std::string sig;
    const char* native;
    uint8_t load_partial;
    void* fn;
};

constexpr unsigned kSavedBits = 0x2000 | 0x0004 | 0x0001 | 0x4000 | 0x0100;
constexpr unsigned kDepthTest = 0x0B71;
constexpr unsigned kTexture2d = 0x0DE1;
constexpr unsigned kLines = 0x0001;
constexpr unsigned kBlend = 0x0BE2;
constexpr unsigned kSrcAlpha = 0x0302;
constexpr unsigned kOneMinusSrcAlpha = 0x0303;
constexpr unsigned kActiveTexture = 0x84E0;
constexpr unsigned kLightmapUnit = 0x84C1;
constexpr unsigned kOffCaps[] = {0x0B50, 0x0B60, 0x0B44, 0x0BC0};
constexpr int kEdges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
constexpr double kGrow = 0.02;
constexpr float kAlpha = 0.9f;
constexpr int kChunksPerUpdate = 4;
constexpr int kSectionSize = 4096;
constexpr int kMaxId = 4096;
constexpr int kOriginWrites = 3;
const char* kDrawSig = "(Ljava/lang/Object;F)V";
const char* kForgeClient = "net/minecraftforge/client/MinecraftForgeClient";

using ChunkKey = std::pair<int, int>;

State state = State::Unknown;
Gl gl;
jvmtiEnv* patcher = nullptr;
jclass helper = nullptr;
jclass forge_client = nullptr;
jmethodID forge_pass = nullptr;
jobject world_ref = nullptr;
jfieldID world_fid = nullptr;
jfieldID sections_fid = nullptr;
jfieldID data_fid = nullptr;
jmethodID get_chunk = nullptr;
jfieldID pos_fid[3] = {};
jfieldID prev_fid[3] = {};
bool wide = false;
std::string helper_name;
std::string entity_check;
std::vector<std::string> viewer_chain;
std::array<int8_t, kMaxId> kind_of;
std::array<bool, kKindCount> shown = {};
std::map<ChunkKey, std::vector<Found>> chunks;
std::mutex chunks_mutex;
int cursor = 0;
bool active = false;
float range = 32.0f;
float thickness = 2.0f;

bool resolve_gl() {
    return load_gl("glPushAttrib", gl.push_attrib) && load_gl("glPopAttrib", gl.pop_attrib) && load_gl("glEnable", gl.enable) &&
           load_gl("glDisable", gl.disable) && load_gl("glBegin", gl.begin) && load_gl("glEnd", gl.end) && load_gl("glVertex3d", gl.vertex) &&
           load_gl("glColor4f", gl.color) && load_gl("glLineWidth", gl.line_width) && load_gl("glBlendFunc", gl.blend_func) &&
           load_gl("glGetIntegerv", gl.get_integer) && load_gl("glActiveTexture", "glActiveTextureARB", gl.active_texture) &&
           load_gl("glDepthMask", gl.depth_mask);
}

void build_kinds() {
    kind_of.fill(-1);

    for(size_t k = 0; k < kKindCount; k++) {
        for(int id : kKinds[k].ids) {
            kind_of[id] = static_cast<int8_t>(k);
        }
    }
}

void begin_lines(bool through) {
    int unit = 0;
    gl.get_integer(kActiveTexture, &unit);
    gl.push_attrib(kSavedBits);
    gl.active_texture(kLightmapUnit);
    gl.disable(kTexture2d);
    gl.active_texture(static_cast<unsigned>(unit));
    gl.disable(kTexture2d);

    for(unsigned cap : kOffCaps) {
        gl.disable(cap);
    }

    (through ? gl.disable : gl.enable)(kDepthTest);
    gl.depth_mask(0);
    gl.enable(kBlend);
    gl.blend_func(kSrcAlpha, kOneMinusSrcAlpha);
    gl.line_width(thickness);
    gl.begin(kLines);
}

void end_lines() {
    gl.end();
    gl.pop_attrib();
}

void draw_box(double x, double y, double z) {
    double corners[8][3];

    for(int i = 0; i < 8; i++) {
        corners[i][0] = x + ((i & 1) ? 1.0 + kGrow : -kGrow);
        corners[i][1] = y + ((i & 2) ? 1.0 + kGrow : -kGrow);
        corners[i][2] = z + ((i & 4) ? 1.0 + kGrow : -kGrow);
    }

    for(const auto& edge : kEdges) {
        gl.vertex(corners[edge[0]][0], corners[edge[0]][1], corners[edge[0]][2]);
        gl.vertex(corners[edge[1]][0], corners[edge[1]][1], corners[edge[1]][2]);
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

        const float* rgb = kKinds[block.kind].color;
        gl.color(rgb[0], rgb[1], rgb[2], kAlpha);
        draw_box(dx, dy, dz);
    }
}

void draw(JNIEnv* env, jobject viewer, jfloat partial, bool through) {
    if(!active || !viewer) {
        return;
    }

    double cam[3];

    for(int k = 0; k < 3; k++) {
        double prev = env->GetDoubleField(viewer, prev_fid[k]);
        cam[k] = prev + (env->GetDoubleField(viewer, pos_fid[k]) - prev) * partial;
    }

    std::lock_guard<std::mutex> lock(chunks_mutex);
    begin_lines(through);

    for(const auto& entry : chunks) {
        draw_chunk(entry.second, cam);
    }

    end_lines();
}

bool forge_later_pass(JNIEnv* env) {
    return forge_pass && env->CallStaticIntMethod(forge_client, forge_pass) > 0;
}

void JNICALL native_draw_through(JNIEnv* env, jclass, jobject viewer, jfloat partial) {
    if(forge_later_pass(env)) {
        return;
    }

    draw(env, viewer, partial, true);
}

void JNICALL native_draw_visible(JNIEnv* env, jclass, jobject viewer, jfloat partial) {
    draw(env, viewer, partial, false);
}

Hook hooks[] = {
    {nullptr, "", "", "draw_through", 0x25, reinterpret_cast<void*>(native_draw_through)},
    {nullptr, "", "", "draw_visible", 0x24, reinterpret_cast<void*>(native_draw_visible)},
};

bool learn_section(JNIEnv* env, jclass cls) {
    int ints = 0;
    std::vector<jni_util::FieldInfo> arrays;

    for(const jni_util::FieldInfo& field : jni_util::fields_of(patcher, cls)) {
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
    for(const jni_util::FieldInfo& field : jni_util::fields_of(patcher, cls)) {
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

    if(!shaped || shifts(class_patch::live_code(patcher, cls, method.id))) {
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
        for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, cls)) {
            found = found || chunk_getter(env, cls, method);
        }

        return found;
    });

    return found;
}

bool learn_world(JNIEnv* env) {
    jobject minecraft = Game::instance().minecraft();
    jclass cls = env->GetObjectClass(minecraft);

    for(const jni_util::FieldInfo& field : jni_util::fields_of(patcher, cls)) {
        bool game_object = !world_fid && field.sig[0] == 'L' && field.sig.rfind("Ljava/", 0) != 0;
        jobject value = game_object ? env->GetObjectField(minecraft, field.id) : nullptr;
        jclass value_class = value ? env->GetObjectClass(value) : nullptr;
        world_fid = value_class && world_class(env, value_class) ? field.id : world_fid;
        jni_util::drop(env, {value_class, value});
    }

    env->DeleteLocalRef(cls);

    return world_fid != nullptr;
}

std::vector<std::string> distance_fields(const std::vector<class_patch::Instruction>& code, const std::string& owner) {
    std::vector<std::string> names;

    for(size_t i = 0; i + 1 < code.size() && names.size() < 3; i++) {
        bool loads = code[i + 1].op == 0x27 || code[i + 1].op == 0x29 || code[i + 1].op == 0x18;

        if(code[i].op == 0xB4 && code[i].owner == owner && code[i].desc == "D" && loads) {
            names.push_back(code[i].name);
        }
    }

    return names;
}

void collect_prev(const std::vector<class_patch::Instruction>& code, const std::string& owner, const std::vector<std::string>& pos,
    std::vector<std::string>& prev) {
    for(size_t i = 0; i + 2 < code.size(); i++) {
        auto axis = std::find(pos.begin(), pos.end(), code[i].name);
        size_t next = code[i + 1].op == 0x5D ? i + 2 : i + 1;
        bool pair = code[i].op == 0xB5 && code[i].owner == owner && axis != pos.end() && code[next].op == 0xB5 && code[next].owner == owner;

        if(pair && code[next].desc == "D" && prev[axis - pos.begin()].empty()) {
            prev[axis - pos.begin()] = code[next].name;
        }
    }
}

bool learn_positions(JNIEnv* env, jclass entity) {
    std::string owner = jni_util::class_name(patcher, entity);
    std::vector<jni_util::MethodInfo> methods = jni_util::methods_of(patcher, entity);
    std::vector<std::string> pos;
    std::vector<std::string> prev(3);

    for(const jni_util::MethodInfo& method : methods) {
        if(pos.size() != 3 && method.sig == "(DDD)D" && !(method.mods & jni_util::kNoBody)) {
            pos = distance_fields(class_patch::live_code(patcher, entity, method.id), owner);
        }
    }

    if(pos.size() != 3) {
        return false;
    }

    for(const jni_util::MethodInfo& method : methods) {
        if(!(method.mods & jni_util::kNoBody)) {
            collect_prev(class_patch::live_code(patcher, entity, method.id), owner, pos, prev);
        }
    }

    for(int k = 0; k < 3; k++) {
        pos_fid[k] = jni_util::field_id(env, entity, pos[k].c_str(), "D");
        prev_fid[k] = prev[k].empty() ? nullptr : jni_util::field_id(env, entity, prev[k].c_str(), "D");
    }

    return std::all_of(std::begin(pos_fid), std::end(pos_fid), [](jfieldID id) { return id != nullptr; }) &&
           std::all_of(std::begin(prev_fid), std::end(prev_fid), [](jfieldID id) { return id != nullptr; });
}

bool entity_pass_sig(const std::string& sig) {
    size_t split = sig.find(';');
    bool shaped = sig.rfind("(L", 0) == 0 && sig.size() > 6 && sig.compare(sig.size() - 4, 4, ";F)V") == 0 &&
                  std::count(sig.begin(), sig.end(), ';') == 2;

    return shaped && std::find(viewer_chain.begin(), viewer_chain.end(), sig.substr(2, split - 2)) != viewer_chain.end();
}

bool particle_pass_sig(const std::string& sig) {
    bool shaped = sig.rfind("(L", 0) == 0 && sig.size() > 6 && sig.compare(sig.size() - 4, 4, ";F)V") == 0 &&
                  std::count(sig.begin(), sig.end(), ';') == 1;

    return shaped && std::find(viewer_chain.begin(), viewer_chain.end(), sig.substr(2, sig.size() - 6)) != viewer_chain.end();
}

bool checks_entities(const std::vector<class_patch::Instruction>& code) {
    return std::any_of(code.begin(), code.end(), [](const class_patch::Instruction& ins) {
        return ins.op >= 0xB6 && ins.op <= 0xB9 && ins.desc == entity_check;
    });
}

bool sets_view_origin(const std::vector<class_patch::Instruction>& code) {
    auto writes = std::count_if(code.begin(), code.end(), [](const class_patch::Instruction& ins) {
        return ins.op == 0xB3 && ins.desc == "D";
    });

    return writes >= kOriginWrites;
}

bool learn_hook(JNIEnv* env, Hook& hook, bool (*sig_ok)(const std::string&), class_patch::CodeCheck code_ok) {
    class_patch::FoundMethod found = class_patch::find_minecraft_method(env, patcher, sig_ok, code_ok);

    if(!found.cls) {
        return false;
    }

    hook.cls = static_cast<jclass>(env->NewGlobalRef(found.cls));
    hook.method = found.name;
    hook.sig = found.sig;
    env->DeleteLocalRef(found.cls);

    return true;
}

bool find_hooks(JNIEnv* env, jobject player) {
    jclass cls = env->GetObjectClass(player);
    jclass base = jni_util::base_class(env, player);
    viewer_chain = jni_util::class_chain(env, cls);
    entity_check = "(L" + jni_util::class_name(patcher, base) + ";F)Z";
    jni_util::drop(env, {cls, base});
    learn_hook(env, hooks[1], particle_pass_sig, sets_view_origin);

    return learn_hook(env, hooks[0], entity_pass_sig, checks_entities);
}

void learn_forge(JNIEnv* env) {
    jclass cls = jni_util::load_class(env, hooks[0].cls, kForgeClient);
    jmethodID pass = cls ? env->GetStaticMethodID(cls, "getRenderPass", "()I") : nullptr;
    forge_pass = jni_util::clear(env) ? nullptr : pass;
    forge_client = forge_pass ? static_cast<jclass>(env->NewGlobalRef(cls)) : nullptr;
    jni_util::drop(env, {cls});
}

bool define_helper(JNIEnv* env) {
    helper_name = jni_util::class_name(patcher, hooks[0].cls) + "$BlockEsp";
    helper = class_patch::native_helper(env, hooks[0].cls, helper_name, {
        {hooks[0].native, kDrawSig, hooks[0].fn},
        {hooks[1].native, kDrawSig, hooks[1].fn},
    });

    return helper != nullptr;
}

std::vector<unsigned char> patch_hook(const unsigned char* data, size_t length, const Hook& hook) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, hook.method, hook.sig, info);

    if(!code_pos) {
        return {};
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t draw_ref = pool.method_ref(pool.class_ref(helper_name), hook.native, kDrawSig);
    std::vector<uint8_t> prefix = {
        0x2B,
        hook.load_partial,
        0xB8, static_cast<uint8_t>(draw_ref >> 8), static_cast<uint8_t>(draw_ref),
    };

    return class_patch::insert_prefix(data, length, info, code_pos, pool, prefix, 2);
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(!redefined || !helper) {
        return;
    }

    for(const Hook& hook : hooks) {
        if(hook.cls && env->IsSameObject(redefined, hook.cls)) {
            class_patch::hand_back(jvmti, patch_hook(data, static_cast<size_t>(length), hook), new_length, new_data);

            return;
        }
    }
}

bool setup(JNIEnv* env, jobject player) {
    patcher = class_patch::create(env, on_class_file);

    if(!patcher || !resolve_gl()) {
        wraith_log << "[Wraith] Block ESP: OpenGL not found" << std::endl;

        return false;
    }

    jclass entity = jni_util::base_class(env, player);
    bool world = learn_world(env);
    bool positions = learn_positions(env, entity);
    env->DeleteLocalRef(entity);

    if(!world || !positions || !find_hooks(env, player) || !define_helper(env)) {
        wraith_log << "[Wraith] Block ESP: world=" << world << " positions=" << positions << " render pass=" << (hooks[0].cls != nullptr) << std::endl;

        return false;
    }

    build_kinds();
    learn_forge(env);
    bool ok = class_patch::retransform(env, patcher, hooks[0].cls);
    bool visible = hooks[1].cls && class_patch::retransform(env, patcher, hooks[1].cls);
    wraith_log << "[Wraith] Block ESP: patched " << helper_name << " wide=" << wide << " visible pass=" << visible << " forge=" << (forge_pass != nullptr) << " ok=" << ok << std::endl;

    return ok;
}

bool ready(JNIEnv* env) {
    if(state != State::Unknown) {
        return state == State::Ready;
    }

    jobject player = Game::instance().local_player(env);

    if(!player) {
        return false;
    }

    state = setup(env, player) ? State::Ready : State::Unavailable;
    env->DeleteLocalRef(player);

    return state == State::Ready;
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
    int pcx = static_cast<int>(std::floor(env->GetDoubleField(player, pos_fid[0]) / 16.0));
    int pcz = static_cast<int>(std::floor(env->GetDoubleField(player, pos_fid[2]) / 16.0));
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
    active = module.enabled && ready(env);
    range = module.setting("Range")->float_val;
    thickness = module.setting("Thickness")->float_val;

    for(size_t k = 0; k < kKindCount; k++) {
        shown[k] = module.setting(kKinds[k].name)->bool_val;
    }

    jobject world = active ? env->GetObjectField(Game::instance().minecraft(), world_fid) : nullptr;
    jobject player = world ? Game::instance().local_player(env) : nullptr;

    if(player) {
        track_world(env, world);
        scan_around(env, world, player);
    }

    jni_util::drop(env, {player, world});
}
}
}
