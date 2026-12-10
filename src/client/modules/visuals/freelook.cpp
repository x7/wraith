#include "../module.h"
#include "../../core/log.h"
#include "../../jni/class_patch.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"

#include <algorithm>
#include <string>
#include <vector>

namespace wraith {
namespace {
using player::Rotation;
using player::Pitch;
using player::Yaw;
using player::PrevPitch;
using player::PrevYaw;
using player::RotationCount;

void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Freelook";
    module.category = "Visuals";
    module.description = "Hold to look around without turning";
    module.hold_bind = true;
    module.update = update;

    return module;
}

RegisterModule registration(create);

enum class State {
    Unknown,
    Ready,
    Unavailable
};

const char* kViewNatives[RotationCount] = {"pitch", "yaw", "prev_pitch", "prev_yaw"};
const char* kViewSig = "(Ljava/lang/Object;)F";
const char* kLookingSig = "(Ljava/lang/Object;)Z";
const char* kCameraSig = "(I)F";

struct Handler {
    std::string name;
    std::string desc;
    bool is_static = false;
    int rotation = -1;
};

State state = State::Unknown;
jvmtiEnv* patcher = nullptr;
jclass entity = nullptr;
jclass renderer = nullptr;
jclass helper = nullptr;
jobject player_ref = nullptr;
std::string helper_name;
std::string set_angles;
std::string orient_name;
std::vector<std::string> player_chain;
std::string rotation_names[RotationCount];
jfieldID rotation_fids[RotationCount] = {};
std::vector<Handler> handlers;
jfieldID view_fid = nullptr;
bool looking = false;
float camera_yaw = 0.0f;
float camera_pitch = 0.0f;
jint saved_view = 0;

jboolean JNICALL native_turn(JNIEnv* env, jclass, jobject target, jfloat yaw, jfloat pitch) {
    if(!looking || !env->IsSameObject(target, player_ref)) {
        return JNI_FALSE;
    }

    camera_yaw += yaw * 0.15f;
    camera_pitch = std::clamp(camera_pitch - pitch * 0.15f, -90.0f, 90.0f);

    return JNI_TRUE;
}

bool freelooking(JNIEnv* env, jobject target) {
    return looking && env->IsSameObject(target, player_ref);
}

jfloat camera(Rotation rotation) {
    return rotation == Pitch || rotation == PrevPitch ? camera_pitch : camera_yaw;
}

jfloat view(JNIEnv* env, jobject target, Rotation rotation) {
    if(freelooking(env, target)) {
        return camera(rotation);
    }

    return env->GetFloatField(target, rotation_fids[rotation]);
}

jboolean JNICALL native_looking(JNIEnv* env, jclass, jobject target) {
    return freelooking(env, target) ? JNI_TRUE : JNI_FALSE;
}

jfloat JNICALL native_camera(JNIEnv*, jclass, jint rotation) {
    return camera(static_cast<Rotation>(rotation));
}

jfloat JNICALL native_pitch(JNIEnv* env, jclass, jobject target) {
    return view(env, target, Pitch);
}

jfloat JNICALL native_yaw(JNIEnv* env, jclass, jobject target) {
    return view(env, target, Yaw);
}

jfloat JNICALL native_prev_pitch(JNIEnv* env, jclass, jobject target) {
    return view(env, target, PrevPitch);
}

jfloat JNICALL native_prev_yaw(JNIEnv* env, jclass, jobject target) {
    return view(env, target, PrevYaw);
}

bool player_type(const std::string& name) {
    return std::find(player_chain.begin(), player_chain.end(), name) != player_chain.end();
}

int rotation_of(const class_patch::Instruction& ins) {
    bool read = ins.op == 0xB4 && ins.desc == "F" && player_type(ins.owner);

    for(int i = 0; i < RotationCount && read; i++) {
        if(ins.name == rotation_names[i]) {
            return i;
        }
    }

    return -1;
}

bool handler_call(const class_patch::Instruction& ins) {
    bool invoke = (ins.op == 0xB6 || ins.op == 0xB7 || ins.op == 0xB8) && ins.desc.rfind("(L", 0) == 0 && ins.desc.back() == 'F';

    return invoke && player_type(ins.desc.substr(2, ins.desc.find(';') - 2));
}

int first_rotation(const std::vector<class_patch::Instruction>& code) {
    for(const class_patch::Instruction& ins : code) {
        int rotation = rotation_of(ins);

        if(rotation >= 0) {
            return rotation;
        }
    }

    return -1;
}

int named_rotation(const std::string& name) {
    for(int i = 0; i < RotationCount; i++) {
        std::string suffix = "$" + rotation_names[i];

        if(name.size() > suffix.size() && name.compare(name.size() - suffix.size(), std::string::npos, suffix) == 0) {
            return i;
        }
    }

    return -1;
}

void learn_player_chain(JNIEnv* env, jobject player) {
    jclass cls = env->GetObjectClass(player);
    player_chain = jni_util::class_chain(env, cls);
    env->DeleteLocalRef(cls);
}

bool find_set_angles(JNIEnv* env, jobject player) {
    learn_player_chain(env, player);
    const player::Rotations* found = player::rotations(env, player);

    if(!found) {
        return false;
    }

    set_angles = found->method;
    std::copy(found->names, found->names + RotationCount, rotation_names);
    std::copy(found->fids, found->fids + RotationCount, rotation_fids);
    jclass base = jni_util::base_class(env, player);
    entity = static_cast<jclass>(env->NewGlobalRef(base));
    env->DeleteLocalRef(base);

    return true;
}

bool orients_camera(const std::vector<class_patch::Instruction>& code) {
    int reads = 0;

    for(const class_patch::Instruction& ins : code) {
        reads += rotation_of(ins) >= 0 || handler_call(ins) ? 1 : 0;
    }

    return reads >= 12;
}

void learn_handler(jclass cls, const class_patch::Instruction& call) {
    for(const Handler& known : handlers) {
        if(known.name == call.name && known.desc == call.desc) {
            return;
        }
    }

    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, cls)) {
        if(method.name != call.name || method.sig != call.desc) {
            continue;
        }

        int rotation = named_rotation(method.name);
        rotation = rotation >= 0 ? rotation : first_rotation(class_patch::live_code(patcher, cls, method.id));

        if(rotation >= 0) {
            handlers.push_back({method.name, method.sig, (method.mods & jni_util::kStatic) != 0, rotation});
        }
    }
}

bool find_orient_camera(JNIEnv* env) {
    class_patch::FoundMethod found = class_patch::find_minecraft_method(env, patcher, "(F)V", orients_camera);

    if(!found.cls) {
        return false;
    }

    std::string owner = jni_util::class_name(patcher, found.cls);

    for(const class_patch::Instruction& ins : found.code) {
        if(handler_call(ins) && ins.owner == owner) {
            learn_handler(found.cls, ins);
        }
    }

    renderer = static_cast<jclass>(env->NewGlobalRef(found.cls));
    orient_name = found.name;
    env->DeleteLocalRef(found.cls);

    return true;
}

bool define_helper(JNIEnv* env) {
    helper_name = jni_util::class_name(patcher, entity) + "$Freelook";
    helper = class_patch::native_helper(env, entity, helper_name, {
        {"turn", "(Ljava/lang/Object;FF)Z", reinterpret_cast<void*>(native_turn)},
        {"pitch", kViewSig, reinterpret_cast<void*>(native_pitch)},
        {"yaw", kViewSig, reinterpret_cast<void*>(native_yaw)},
        {"prev_pitch", kViewSig, reinterpret_cast<void*>(native_prev_pitch)},
        {"prev_yaw", kViewSig, reinterpret_cast<void*>(native_prev_yaw)},
        {"looking", kLookingSig, reinterpret_cast<void*>(native_looking)},
        {"camera", kCameraSig, reinterpret_cast<void*>(native_camera)},
    });

    return helper != nullptr;
}

std::vector<unsigned char> patch_set_angles(const unsigned char* data, size_t length) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, set_angles, "(FF)V", info);

    if(!code_pos) {
        return {};
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t turn = pool.method_ref(pool.class_ref(helper_name), "turn", "(Ljava/lang/Object;FF)Z");
    std::vector<uint8_t> prefix = {
        0x2A,
        0x23,
        0x24,
        0xB8, static_cast<uint8_t>(turn >> 8), static_cast<uint8_t>(turn),
        0x99, 0x00, 0x04,
        0xB1,
    };

    return class_patch::insert_prefix(data, length, info, code_pos, pool, prefix, 3);
}

std::vector<unsigned char> patch_orient_camera(const unsigned char* data, size_t length) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, orient_name, "(F)V", info);

    if(!code_pos) {
        return {};
    }

    std::vector<class_patch::Instruction> code = class_patch::decode_method(data, info, code_pos);
    class_patch::ClassWriter pool(info.pool_count);
    uint16_t helper_ref = pool.class_ref(helper_name);
    uint16_t refs[RotationCount];

    for(int i = 0; i < RotationCount; i++) {
        refs[i] = pool.method_ref(helper_ref, kViewNatives[i], kViewSig);
    }

    std::vector<unsigned char> result = pool.extend(data, length, info);
    size_t code_start = code_pos + 14 + pool.pool_size();

    for(const class_patch::Instruction& ins : code) {
        int rotation = rotation_of(ins);

        if(rotation >= 0) {
            class_patch::put_instruction(result, code_start + ins.pc, 0xB8, refs[rotation]);
        }
    }

    return result;
}

std::vector<unsigned char> prefix_handler(const std::vector<unsigned char>& data, const Handler& handler) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data.data(), handler.name, handler.desc, info);

    if(!code_pos) {
        return data;
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t helper_ref = pool.class_ref(helper_name);
    uint16_t looking_ref = pool.method_ref(helper_ref, "looking", kLookingSig);
    uint16_t camera_ref = pool.method_ref(helper_ref, "camera", kCameraSig);
    std::vector<uint8_t> prefix = {
        static_cast<uint8_t>(handler.is_static ? 0x2A : 0x2B),
        0xB8, static_cast<uint8_t>(looking_ref >> 8), static_cast<uint8_t>(looking_ref),
        0x99, 0x00, 0x08,
        static_cast<uint8_t>(0x03 + handler.rotation),
        0xB8, static_cast<uint8_t>(camera_ref >> 8), static_cast<uint8_t>(camera_ref),
        0xAE,
    };
    std::vector<unsigned char> result = class_patch::insert_prefix(data.data(), data.size(), info, code_pos, pool, prefix, 1);

    return result.empty() ? data : result;
}

std::vector<unsigned char> patch_renderer(const unsigned char* data, size_t length) {
    std::vector<unsigned char> result = patch_orient_camera(data, length);

    for(const Handler& handler : result.empty() ? std::vector<Handler>() : handlers) {
        result = prefix_handler(result, handler);
    }

    return result;
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(!redefined || !helper) {
        return;
    }

    if(env->IsSameObject(redefined, entity)) {
        class_patch::hand_back(jvmti, patch_set_angles(data, static_cast<size_t>(length)), new_length, new_data);
    }

    if(env->IsSameObject(redefined, renderer)) {
        class_patch::hand_back(jvmti, patch_renderer(data, static_cast<size_t>(length)), new_length, new_data);
    }
}

bool ready(JNIEnv* env, jobject player) {
    if(state != State::Unknown) {
        return state == State::Ready;
    }

    state = State::Unavailable;
    patcher = class_patch::create(env, on_class_file);
    view_fid = patcher ? player::view_field(env) : nullptr;

    if(!view_fid || !find_set_angles(env, player) || !find_orient_camera(env) || !define_helper(env)) {
        wraith_log << "[Wraith] Freelook: camera code not found (view=" << (view_fid != nullptr) << " entity=" << (entity != nullptr)
                   << " renderer=" << (renderer != nullptr) << ")" << std::endl;

        return false;
    }

    bool ok = class_patch::retransform(env, patcher, entity) && class_patch::retransform(env, patcher, renderer);
    state = ok ? State::Ready : State::Unavailable;
    wraith_log << "[Wraith] Freelook: patched " << set_angles << " and " << orient_name << " handlers=" << handlers.size() << " ok=" << ok << std::endl;

    return ok;
}

void set_view(JNIEnv* env, jint view) {
    jobject options = player::settings(env);

    if(options) {
        env->SetIntField(options, view_fid, view);
    }

    jni_util::drop(env, {options});
}

void start(JNIEnv* env, jobject player) {
    if(player_ref) {
        env->DeleteGlobalRef(player_ref);
    }

    player_ref = env->NewGlobalRef(player);
    camera_yaw = env->GetFloatField(player, rotation_fids[Yaw]);
    camera_pitch = env->GetFloatField(player, rotation_fids[Pitch]);
    saved_view = player::view_mode(env);
    set_view(env, 1);
    looking = true;
}

void stop(JNIEnv* env) {
    looking = false;
    set_view(env, saved_view);
}

void update(JNIEnv* env, Module& module, bool) {
    jobject player = module.enabled ? Game::instance().local_player(env) : nullptr;
    bool want = player && ready(env, player);

    if(want && !looking) {
        start(env, player);
    }

    if(!want && looking) {
        stop(env);
    }

    jni_util::drop(env, {player});
}
}
}
