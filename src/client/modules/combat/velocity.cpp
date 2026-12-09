#include "../module.h"
#include "../../core/log.h"
#include "../../input/input.h"
#include "../../jni/class_patch.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"

#include <algorithm>
#include <chrono>
#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Setting percent(Setting setting, int visible_mode) {
    setting.suffix = "%";
    setting.visible_if = visible_mode >= 0 ? "Mode" : "";
    setting.visible_mode = visible_mode;

    return setting;
}

Module create() {
    Module module;
    module.name = "Velocity";
    module.category = "Combat";
    module.description = "Reduces or reverses the knockback you take";
    module.settings.push_back(make_mode("Mode", {"Regular", "Reverse", "Jump Reset"}));
    module.settings.push_back(percent(make_slider("Horizontal", 90.0f, 0.0f, 100.0f), 0));
    module.settings.push_back(percent(make_slider("Vertical", 100.0f, 0.0f, 100.0f), 0));
    module.settings.push_back(percent(make_slider("Chance", 100.0f, 0.0f, 100.0f), -1));
    module.settings.push_back(make_toggle("Only While Sprinting", false));
    module.update = update;

    return module;
}

RegisterModule registration(create);

enum class VelocityMode {
    Regular,
    Reverse,
    JumpReset
};

enum class State {
    Unknown,
    Ready,
    Unavailable
};


constexpr auto kJumpHold = std::chrono::milliseconds(100);

State state = State::Unknown;
jvmtiEnv* patcher = nullptr;
jclass entity = nullptr;
jclass helper = nullptr;
std::string set_velocity;
std::string helper_name;
jfieldID player_fid = nullptr;
jfieldID chance_fid = nullptr;
jfieldID horizontal_fid = nullptr;
jfieldID vertical_fid = nullptr;
int prev_hurt = 0;
bool was_grounded = false;
bool jumping = false;
std::chrono::steady_clock::time_point jump_end;

bool shaped_like_set_velocity(const jni_util::MethodInfo& method) {
    unsigned char* code = nullptr;
    jint length = 0;

    if(method.sig != "(DDD)V" || (method.mods & jni_util::kNoBody) || patcher->GetBytecodes(method.id, &length, &code) != JVMTI_ERROR_NONE) {
        return false;
    }

    const unsigned char* tail = code + std::max<jint>(length - 17, 0);
    bool shaped = length >= 17 && tail[0] == 0x2A && tail[1] == 0x27 && tail[2] == 0xB5 && tail[5] == 0x2A && tail[6] == 0x29 &&
                  tail[7] == 0xB5 && tail[10] == 0x2A && tail[11] == 0x18 && tail[12] == 0x05 && tail[13] == 0xB5 && tail[16] == 0xB1;
    jni_util::jfree(patcher, code);

    return shaped;
}

bool find_set_velocity(JNIEnv* env, jobject player) {
    jclass base = jni_util::base_class(env, player);
    int found = 0;

    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, base)) {
        if(shaped_like_set_velocity(method)) {
            set_velocity = method.name;
            found++;
        }
    }

    if(found == 1) {
        entity = static_cast<jclass>(env->NewGlobalRef(base));
    }

    env->DeleteLocalRef(base);

    return entity != nullptr;
}

std::vector<uint8_t> helper_bytes() {
    class_patch::ClassWriter writer;
    uint16_t this_class = writer.class_ref(helper_name);
    uint16_t super_class = writer.class_ref("java/lang/Object");
    uint16_t math = writer.class_ref("java/lang/Math");
    uint16_t player = writer.field_ref(this_class, "player", "Ljava/lang/Object;");
    uint16_t active = writer.field_ref(this_class, "active", "Z");
    uint16_t chance = writer.field_ref(this_class, "chance", "D");
    uint16_t horizontal = writer.field_ref(this_class, "horizontal", "D");
    uint16_t vertical = writer.field_ref(this_class, "vertical", "D");
    uint16_t random = writer.method_ref(math, "random", "()D");
    uint16_t max = writer.method_ref(math, "max", "(DD)D");
    uint16_t min = writer.method_ref(math, "min", "(DD)D");
    auto hi = [](uint16_t value) {
        return static_cast<uint8_t>(value >> 8);
    };
    auto lo = [](uint16_t value) {
        return static_cast<uint8_t>(value);
    };

    writer.add_field("player", "Ljava/lang/Object;", 0x0009);
    writer.add_field("active", "Z", 0x0009);
    writer.add_field("chance", "D", 0x0009);
    writer.add_field("horizontal", "D", 0x0009);
    writer.add_field("vertical", "D", 0x0009);
    writer.add_method("roll", "(Ljava/lang/Object;)V", 4, 1, {
        0x2A,
        0xB2, hi(player), lo(player),
        0xA6, 0x00, 0x12,
        0xB8, hi(random), lo(random),
        0xB2, hi(chance), lo(chance),
        0x98,
        0x9C, 0x00, 0x08,
        0x04,
        0xB3, hi(active), lo(active),
        0xB1,
        0x03,
        0xB3, hi(active), lo(active),
        0xB1,
    }, 0x0009);
    writer.add_method("x", "(D)D", 4, 2, {
        0xB2, hi(active), lo(active),
        0x99, 0x00, 0x09,
        0x26,
        0xB2, hi(horizontal), lo(horizontal),
        0x6B,
        0xAF,
        0x26,
        0xAF,
    }, 0x0009);
    writer.add_method("y", "(D)D", 6, 2, {
        0xB2, hi(active), lo(active),
        0x99, 0x00, 0x13,
        0x26,
        0x0E,
        0xB8, hi(max), lo(max),
        0xB2, hi(vertical), lo(vertical),
        0x6B,
        0x26,
        0x0E,
        0xB8, hi(min), lo(min),
        0x63,
        0xAF,
        0x26,
        0xAF,
    }, 0x0009);

    return writer.finish(this_class, super_class, 49);
}

std::vector<unsigned char> patch_set_velocity(const unsigned char* data, size_t length) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, set_velocity, "(DDD)V", info);

    if(!code_pos) {
        return {};
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t helper_ref = pool.class_ref(helper_name);
    uint16_t roll = pool.method_ref(helper_ref, "roll", "(Ljava/lang/Object;)V");
    uint16_t x = pool.method_ref(helper_ref, "x", "(D)D");
    uint16_t y = pool.method_ref(helper_ref, "y", "(D)D");
    std::vector<uint8_t> prefix = {
        0x2A,
        0xB8, static_cast<uint8_t>(roll >> 8), static_cast<uint8_t>(roll),
        0x27,
        0xB8, static_cast<uint8_t>(x >> 8), static_cast<uint8_t>(x),
        0x48,
        0x29,
        0xB8, static_cast<uint8_t>(y >> 8), static_cast<uint8_t>(y),
        0x4A,
        0x18, 0x05,
        0xB8, static_cast<uint8_t>(x >> 8), static_cast<uint8_t>(x),
        0x39, 0x05,
    };

    return class_patch::insert_prefix(data, length, info, code_pos, pool, prefix, 2);
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(!redefined || !helper || !env->IsSameObject(redefined, entity)) {
        return;
    }

    class_patch::hand_back(jvmti, patch_set_velocity(data, static_cast<size_t>(length)), new_length, new_data);
}

bool define_helper(JNIEnv* env) {
    helper_name = jni_util::class_name(patcher, entity) + "$Velocity";
    jclass cls = jni_util::load_class(env, entity, helper_name);

    if(!cls) {
        std::vector<uint8_t> bytes = helper_bytes();
        jobject loader = jni_util::class_loader(env, entity);
        cls = env->DefineClass(helper_name.c_str(), loader, reinterpret_cast<const jbyte*>(bytes.data()), static_cast<jsize>(bytes.size()));
        cls = jni_util::clear(env) ? nullptr : cls;
        jni_util::drop(env, {loader});
    }

    if(!cls) {
        return false;
    }

    helper = static_cast<jclass>(env->NewGlobalRef(cls));
    env->DeleteLocalRef(cls);
    player_fid = env->GetStaticFieldID(helper, "player", "Ljava/lang/Object;");
    chance_fid = env->GetStaticFieldID(helper, "chance", "D");
    horizontal_fid = env->GetStaticFieldID(helper, "horizontal", "D");
    vertical_fid = env->GetStaticFieldID(helper, "vertical", "D");

    return !jni_util::clear(env) && player_fid && chance_fid && horizontal_fid && vertical_fid;
}

bool ready(JNIEnv* env, jobject player) {
    if(state != State::Unknown) {
        return state == State::Ready;
    }

    state = State::Unavailable;
    patcher = class_patch::create(env, on_class_file);

    if(!patcher || !find_set_velocity(env, player) || !define_helper(env)) {
        wraith_log << "[Wraith] Velocity: setVelocity not found" << std::endl;

        return false;
    }

    bool ok = class_patch::retransform(env, patcher, entity);
    state = ok ? State::Ready : State::Unavailable;
    wraith_log << "[Wraith] Velocity: patched " << set_velocity << " ok=" << ok << std::endl;

    return ok;
}

void release_jump(JNIEnv* env) {
    if(!jumping) {
        return;
    }

    jumping = false;
    Input& input = Input::instance();
    jobject key = input.keybind("key.jump");

    if(key) {
        input.set_keybind_down(env, key, input.keybind_held(env, key));
    }
}

bool fresh_hit(JNIEnv* env, jobject player) {
    int hurt = player::hurt_time(env, player);
    bool hit = hurt > prev_hurt && hurt >= 9;
    prev_hurt = hurt;

    return hit;
}

void jump_reset(JNIEnv* env, jobject player, float chance, bool playing) {
    jobject key = Input::instance().keybind("key.jump");
    bool hit = fresh_hit(env, player);
    bool grounded = player::on_ground(env, player);
    bool standing = grounded && was_grounded;
    auto now = std::chrono::steady_clock::now();
    was_grounded = grounded;

    if(key && hit && standing && playing && !jumping && random_between(0.0f, 100.0f) < chance) {
        jumping = true;
        jump_end = now + kJumpHold;
    }

    if(!jumping) {
        return;
    }

    if(!grounded || now >= jump_end) {
        release_jump(env);

        return;
    }

    Input::instance().set_keybind_down(env, key, true);
}

void push_knockback(JNIEnv* env, Module& module, jobject player, float chance) {
    bool on = player && ready(env, player);

    if(!helper) {
        return;
    }

    bool reverse = static_cast<VelocityMode>(module.setting("Mode")->mode_index) == VelocityMode::Reverse;
    double horizontal = reverse ? -1.0 : module.setting("Horizontal")->float_val / 100.0;
    double vertical = reverse ? 1.0 : module.setting("Vertical")->float_val / 100.0;
    env->SetStaticObjectField(helper, player_fid, on ? player : nullptr);
    env->SetStaticDoubleField(helper, chance_fid, on ? chance / 100.0 : 0.0);
    env->SetStaticDoubleField(helper, horizontal_fid, horizontal);
    env->SetStaticDoubleField(helper, vertical_fid, vertical);
}

void update(JNIEnv* env, Module& module, bool playing) {
    jobject player = module.enabled ? Game::instance().local_player(env) : nullptr;
    bool jump_mode = player && static_cast<VelocityMode>(module.setting("Mode")->mode_index) == VelocityMode::JumpReset;
    bool sprint_ok = !module.setting("Only While Sprinting")->bool_val || (player && player::sprinting(env, player));
    float chance = sprint_ok ? module.setting("Chance")->float_val : 0.0f;

    if(jump_mode) {
        jump_reset(env, player, chance, playing);
    }

    if(!jump_mode) {
        release_jump(env);
    }

    push_knockback(env, module, player, jump_mode ? 0.0f : chance);
    jni_util::drop(env, {player});
}
}
}
