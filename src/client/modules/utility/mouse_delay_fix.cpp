#include "../module.h"
#include "../../core/log.h"
#include "../../jni/chat.h"
#include "../../jni/class_patch.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/mc_mappings.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <utility>
#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Mouse Delay Fix";
    module.category = "Utility";
    module.description = "Fixes hits lagging behind your aim on 1.8";
    module.update = update;

    return module;
}

RegisterModule registration(create);

const Names kGetLook = {
    .mcp = "getLook",
    .srg = "func_70676_i",
    .oneclient = "m_95361306",
    .vanilla_1_8_9 = "d",
};

constexpr jint kNoBody = 0x0008 | 0x0100 | 0x0400;
constexpr unsigned char kPrefixLength = 13;

const std::pair<const char*, const char*> kFixers[] = {
    {"Lclub/sk1er/patcher/", "Patcher"},
    {"Lcom/moonsworth/", "Lunar Client"},
    {"Lnet/labymod/", "LabyMod"},
    {"Lnet/badlion/", "Badlion"},
    {"Lcom/cheatbreaker/", "CheatBreaker"},
    {"Lorg/polyfrost/", "OneClient"},
    {"Lcc/polyfrost/", "OneClient"},
};

enum class FixState {
    Unknown,
    Checking,
    Needed,
    AlreadyFixed,
    Unavailable
};

jvmtiEnv* patcher = nullptr;
jclass living = nullptr;
jclass entity_class = nullptr;
jmethodID look_mid = nullptr;
jmethodID entity_look_mid = nullptr;
jfieldID vec_fids[3] = {};
std::string player_name;
std::string entity_name;
std::string look_name;
std::string look_sig;
FixState state = FixState::Unknown;
bool patched = false;
bool want_patch = false;
bool was_enabled = false;
bool has_last_look = false;
double last_look[3] = {};
int clean_turns = 0;
int laggy_turns = 0;

bool returns_game_object(const jni_util::MethodInfo& method) {
    const std::string& sig = method.sig;

    return !(method.mods & kNoBody) && sig.rfind("(F)L", 0) == 0 && sig.rfind("(F)Ljava/", 0) != 0;
}

bool shaped_like_get_look(const jni_util::MethodInfo& method) {
    unsigned char* code = nullptr;
    jint length = 0;

    if(patcher->GetBytecodes(method.id, &length, &code) != JVMTI_ERROR_NONE || !code) {
        return false;
    }

    bool shaped = length >= 3 && code[0] == 0x23 && code[1] == 0x0C && code[2] == 0x95;
    jni_util::jfree(patcher, code);

    return shaped;
}

bool pick_get_look(jclass living_class, jclass entity_class) {
    std::vector<std::string> inherited;

    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, entity_class)) {
        if(returns_game_object(method)) {
            inherited.push_back(method.name + method.sig);
        }
    }

    std::vector<const char*> names = name_candidates(kGetLook);
    int best_score = 0;
    bool tie = false;

    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, living_class)) {
        bool overrides = returns_game_object(method) && std::find(inherited.begin(), inherited.end(), method.name + method.sig) != inherited.end();
        bool named = std::find(names.begin(), names.end(), method.name) != names.end();
        int score = overrides ? (named ? 2 : 0) + (shaped_like_get_look(method) ? 1 : 0) : 0;

        if(score > best_score) {
            best_score = score;
            tie = false;
            look_name = method.name;
            look_sig = method.sig;
            look_mid = method.id;
            continue;
        }

        tie = tie || (score > 0 && score == best_score);
    }

    if(best_score == 0) {
        wraith_log << "[Wraith] Mouse Delay Fix: no getLook override, not needed on this version" << std::endl;
    }

    return best_score > 0 && !tie;
}

bool visible_from(JNIEnv* env, jclass owner, jclass target, const std::string& name) {
    jclass class_class = env->FindClass("java/lang/Class");
    jmethodID get_loader = env->GetMethodID(class_class, "getClassLoader", "()Ljava/lang/ClassLoader;");
    jmethodID for_name = env->GetStaticMethodID(class_class, "forName", "(Ljava/lang/String;ZLjava/lang/ClassLoader;)Ljava/lang/Class;");
    std::string dotted = name;
    std::replace(dotted.begin(), dotted.end(), '/', '.');
    jobject loader = env->CallObjectMethod(owner, get_loader);
    jstring text = env->NewStringUTF(dotted.c_str());
    jobject found = env->CallStaticObjectMethod(class_class, for_name, text, JNI_FALSE, loader);
    bool same = !jni_util::clear(env) && found && env->IsSameObject(found, target);
    jni_util::drop(env, {found, text, loader, class_class});

    return same;
}

void find_living(JNIEnv* env, jobject player) {
    const char* living_name = McNames::instance().living_class;
    jclass player_class = env->GetObjectClass(player);
    jclass cls = static_cast<jclass>(env->NewLocalRef(player_class));

    while(cls && living_name && jni_util::class_name(patcher, cls) != living_name) {
        jclass parent = env->GetSuperclass(cls);
        env->DeleteLocalRef(cls);
        cls = parent;
    }

    jclass entity = cls ? env->GetSuperclass(cls) : nullptr;
    player_name = jni_util::class_name(patcher, player_class);
    entity_name = jni_util::class_name(patcher, entity);
    bool usable = entity && pick_get_look(cls, entity) && visible_from(env, cls, player_class, player_name);

    if(usable) {
        living = static_cast<jclass>(env->NewGlobalRef(cls));
        entity_class = static_cast<jclass>(env->NewGlobalRef(entity));
        entity_look_mid = jni_util::method_id(env, entity, look_name.c_str(), look_sig.c_str());
    }

    jni_util::drop(env, {entity, cls, player_class});
}

bool shift_first_frame(std::vector<unsigned char>& frames) {
    uint8_t tag = frames[0];

    if(tag < 128) {
        bool shifted = tag != 0 && tag != 64;
        frames[0] = shifted ? tag - 1 : tag;

        return shifted;
    }

    uint16_t delta = class_patch::read_u2(frames.data(), 1);

    if(tag < 247 || delta == 0) {
        return false;
    }

    frames[1] = static_cast<unsigned char>((delta - 1) >> 8);
    frames[2] = static_cast<unsigned char>(delta - 1);

    return true;
}

std::vector<unsigned char> patch_get_look(const unsigned char* data, size_t length) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, look_name, look_sig, info);

    if(!code_pos) {
        return {};
    }

    std::vector<unsigned char> pool;
    uint16_t next = info.pool_count;
    auto add_utf8 = [&](const std::string& text) {
        pool.push_back(1);
        class_patch::put_u2(pool, static_cast<uint16_t>(text.size()));
        pool.insert(pool.end(), text.begin(), text.end());

        return next++;
    };
    auto add_ref = [&](uint8_t tag, uint16_t first, int second) {
        pool.push_back(tag);
        class_patch::put_u2(pool, first);

        if(second >= 0) {
            class_patch::put_u2(pool, static_cast<uint16_t>(second));
        }

        return next++;
    };

    uint16_t player_ref = add_ref(7, add_utf8(player_name), -1);
    uint16_t entity_ref = add_ref(7, add_utf8(entity_name), -1);
    uint16_t name_and_type = add_ref(12, add_utf8(look_name), add_utf8(look_sig));
    uint16_t super_look = add_ref(10, entity_ref, name_and_type);
    auto stack_map_name = std::find(info.strings.begin(), info.strings.end(), "StackMapTable");
    uint16_t stack_map_index = stack_map_name != info.strings.end() ? static_cast<uint16_t>(stack_map_name - info.strings.begin()) : add_utf8("StackMapTable");

    size_t pos = code_pos + 6;
    uint32_t code_length = class_patch::read_u4(data, pos + 4);
    size_t handlers_pos = pos + 8 + code_length;
    uint16_t handler_count = class_patch::read_u2(data, handlers_pos);
    size_t attributes_pos = handlers_pos + 2 + handler_count * 8;
    uint16_t attribute_count = class_patch::read_u2(data, attributes_pos);
    std::vector<unsigned char> old_frames;
    uint16_t frame_count = 1;
    size_t attribute = attributes_pos + 2;

    for(int i = 0; i < attribute_count; i++) {
        uint32_t size = class_patch::read_u4(data, attribute + 2);

        if(info.strings[class_patch::read_u2(data, attribute)] == "StackMapTable") {
            frame_count += class_patch::read_u2(data, attribute + 6);
            old_frames.assign(data + attribute + 8, data + attribute + 6 + size);
        }

        attribute += 6 + size;
    }

    if(!old_frames.empty() && !shift_first_frame(old_frames)) {
        return {};
    }

    std::vector<unsigned char> body;
    class_patch::put_u2(body, std::max<uint16_t>(class_patch::read_u2(data, pos), 2));
    class_patch::put_u2(body, class_patch::read_u2(data, pos + 2));
    class_patch::put_u4(body, code_length + kPrefixLength);
    body.insert(body.end(), {
        0x2A,
        0xC1, static_cast<unsigned char>(player_ref >> 8), static_cast<unsigned char>(player_ref),
        0x99, 0x00, 0x09,
        0x2A,
        0x23,
        0xB7, static_cast<unsigned char>(super_look >> 8), static_cast<unsigned char>(super_look),
        0xB0,
    });
    body.insert(body.end(), data + pos + 8, data + handlers_pos);
    class_patch::put_u2(body, handler_count);

    for(int i = 0; i < handler_count; i++) {
        size_t handler = handlers_pos + 2 + i * 8;
        class_patch::put_u2(body, class_patch::read_u2(data, handler) + kPrefixLength);
        class_patch::put_u2(body, class_patch::read_u2(data, handler + 2) + kPrefixLength);
        class_patch::put_u2(body, class_patch::read_u2(data, handler + 4) + kPrefixLength);
        class_patch::put_u2(body, class_patch::read_u2(data, handler + 6));
    }

    bool needs_frames = info.major >= 50;
    class_patch::put_u2(body, needs_frames ? 1 : 0);

    if(needs_frames) {
        class_patch::put_u2(body, stack_map_index);
        class_patch::put_u4(body, static_cast<uint32_t>(3 + old_frames.size()));
        class_patch::put_u2(body, frame_count);
        body.push_back(kPrefixLength);
        body.insert(body.end(), old_frames.begin(), old_frames.end());
    }

    size_t code_end = code_pos + 6 + class_patch::read_u4(data, code_pos + 2);
    std::vector<unsigned char> result(data, data + 8);
    class_patch::put_u2(result, next);
    result.insert(result.end(), data + 10, data + info.pool_end);
    result.insert(result.end(), pool.begin(), pool.end());
    result.insert(result.end(), data + info.pool_end, data + code_pos + 2);
    class_patch::put_u4(result, static_cast<uint32_t>(body.size()));
    result.insert(result.end(), body.begin(), body.end());
    result.insert(result.end(), data + code_end, data + length);

    return result;
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(!want_patch || !redefined || !env->IsSameObject(redefined, living)) {
        return;
    }

    class_patch::hand_back(jvmti, patch_get_look(data, static_cast<size_t>(length)), new_length, new_data);
}

bool read_vec(JNIEnv* env, jobject vec, double out[3]) {
    if(!vec) {
        return false;
    }

    if(!vec_fids[2]) {
        jclass vec_class = env->GetObjectClass(vec);
        int found = 0;

        for(const jni_util::FieldInfo& field : jni_util::fields_of(patcher, vec_class)) {
            if(field.sig == "D" && found < 3) {
                vec_fids[found++] = field.id;
            }
        }

        env->DeleteLocalRef(vec_class);
    }

    for(int i = 0; i < 3 && vec_fids[2]; i++) {
        out[i] = env->GetDoubleField(vec, vec_fids[i]);
    }

    return vec_fids[2] != nullptr;
}

float angle_between(const double a[3], const double b[3]) {
    double dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    double len = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]) * std::sqrt(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);

    if(len <= 0.0) {
        return 0.0f;
    }

    return static_cast<float>(std::acos(std::clamp(dot / len, -1.0, 1.0)) * 57.29578);
}

std::string fixer_name() {
    jint count = 0;
    jclass* classes = nullptr;
    bool loaded[std::size(kFixers)] = {};

    if(patcher->GetLoadedClasses(&count, &classes) != JVMTI_ERROR_NONE) {
        return "Your client";
    }

    for(int i = 0; i < count; i++) {
        char* sig = nullptr;
        patcher->GetClassSignature(classes[i], &sig, nullptr);

        for(size_t idx = 0; sig && idx < std::size(kFixers); idx++) {
            loaded[idx] = loaded[idx] || std::strncmp(sig, kFixers[idx].first, std::strlen(kFixers[idx].first)) == 0;
        }

        jni_util::jfree(patcher, sig);
    }

    jni_util::jfree(patcher, classes);
    auto first = std::find(std::begin(loaded), std::end(loaded), true);

    return first != std::end(loaded) ? kFixers[first - std::begin(loaded)].second : "Your client";
}

void announce_fixed() {
    std::string name = fixer_name();
    chat::queue("§b[§dWraith§b] §fMouse Delay Fix §8| §e" + name + " already fixes this");
}

void check_turn(JNIEnv* env, jobject player) {
    jobject vanilla = env->CallObjectMethod(player, look_mid, 1.0f);
    jobject fixed = env->CallNonvirtualObjectMethod(player, entity_class, entity_look_mid, 1.0f);
    double vanilla_look[3];
    double fixed_look[3];
    bool read = !jni_util::clear(env) && read_vec(env, vanilla, vanilla_look) && read_vec(env, fixed, fixed_look);
    jni_util::drop(env, {vanilla, fixed});

    if(!read) {
        return;
    }

    bool turning = has_last_look && angle_between(last_look, fixed_look) > 1.0f;
    std::copy(fixed_look, fixed_look + 3, last_look);
    has_last_look = true;

    if(!turning) {
        return;
    }

    float lag = angle_between(vanilla_look, fixed_look);
    laggy_turns += lag >= 0.05f ? 1 : 0;
    clean_turns += lag < 0.05f ? 1 : 0;

    if(laggy_turns > 0) {
        state = FixState::Needed;
    }

    if(clean_turns >= 30 && laggy_turns == 0) {
        state = FixState::AlreadyFixed;
        announce_fixed();
    }
}

void update(JNIEnv* env, Module& module, bool) {
    jobject player = module.enabled ? Game::instance().local_player(env) : nullptr;

    if(player && state == FixState::Unknown) {
        patcher = class_patch::create(env, on_class_file);

        if(patcher) {
            find_living(env, player);
        }

        state = patcher && living ? FixState::Checking : FixState::Unavailable;
    }

    if(player && state == FixState::Checking) {
        check_turn(env, player);
    }

    if(module.enabled && !was_enabled && state == FixState::AlreadyFixed) {
        announce_fixed();
    }

    was_enabled = module.enabled;
    jni_util::drop(env, {player});
    bool want = module.enabled && state == FixState::Needed;

    if(want == patched) {
        return;
    }

    want_patch = want;
    bool ok = class_patch::retransform(env, patcher, living);
    patched = ok && want;
    state = ok ? state : FixState::Unavailable;
}
}
}
