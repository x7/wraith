#include "../module.h"
#include "../../core/log.h"
#include "../../jni/class_patch.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <jvmti.h>
#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "No Hurt Cam";
    module.category = "Visuals";
    module.description = "Disable screen shake on damage";
    module.update = update;

    return module;
}

RegisterModule registration(create);

const std::string kShakeNames[] = {"hurtCameraEffect", "func_78482_e", "m_51533744"};

const char* kCalmSig = "()Z";

jvmtiEnv* patcher = nullptr;
jclass renderer = nullptr;
jclass helper = nullptr;
bool gate = false;
std::string helper_name;
std::string shake_method;
bool tried = false;
bool active = false;

jboolean JNICALL native_calm(JNIEnv*, jclass) {
    return active ? JNI_TRUE : JNI_FALSE;
}

bool reads_field_then(const unsigned char* code, jint length, const std::vector<unsigned char>& ops) {
    for(jint i = 0; i + 3 + static_cast<jint>(ops.size()) <= length; i++) {
        if(code[i] == 0xB4 && std::memcmp(code + i + 3, ops.data(), ops.size()) == 0) {
            return true;
        }
    }

    return false;
}

bool is_shake_method(const jni_util::MethodInfo& method) {
    if(method.sig != "(F)V") {
        return false;
    }

    if(std::find(std::begin(kShakeNames), std::end(kShakeNames), method.name) != std::end(kShakeNames)) {
        return true;
    }

    unsigned char* code = nullptr;
    jint length = 0;

    if(patcher->GetBytecodes(method.id, &length, &code) != JVMTI_ERROR_NONE || !code) {
        return false;
    }

    bool minus_partial_ticks = reads_field_then(code, length, {0x86, 0x23, 0x66});
    bool divided_by_max = reads_field_then(code, length, {0x86, 0x6E});
    jni_util::jfree(patcher, code);

    return length < 400 && minus_partial_ticks && divided_by_max;
}

bool find_shake_method(JNIEnv* env, jclass cls) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, cls)) {
        if(is_shake_method(method)) {
            shake_method = method.name;
            renderer = static_cast<jclass>(env->NewGlobalRef(cls));

            return true;
        }
    }

    return false;
}

void find_renderer(JNIEnv* env) {
    jobject minecraft = Game::instance().minecraft();
    jclass minecraft_class = env->GetObjectClass(minecraft);

    for(const jni_util::FieldInfo& field : jni_util::fields_of(patcher, minecraft_class)) {
        bool game_object = field.sig[0] == 'L' && field.sig.rfind("Ljava/", 0) != 0;
        jobject value = game_object ? env->GetObjectField(minecraft, field.id) : nullptr;
        jclass cls = value ? env->GetObjectClass(value) : nullptr;

        if(cls) {
            jni_util::walk_hierarchy(env, cls, [&](jclass current) {
                return find_shake_method(env, current);
            });
        }

        jni_util::clear(env);
        jni_util::drop(env, {cls, value});

        if(renderer) {
            break;
        }
    }

    env->DeleteLocalRef(minecraft_class);
}

std::vector<unsigned char> prefix_calm(const unsigned char* data, size_t length) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, shake_method, "(F)V", info);

    if(!code_pos) {
        return {};
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t calm_ref = pool.method_ref(pool.class_ref(helper_name), "calm", kCalmSig);
    std::vector<uint8_t> prefix = {
        0xB8, static_cast<uint8_t>(calm_ref >> 8), static_cast<uint8_t>(calm_ref),
        0x99, 0x00, 0x04,
        0xB1,
    };

    return class_patch::insert_prefix(data, length, info, code_pos, pool, gate ? class_patch::gated(pool, helper_name, prefix) : prefix, 1);
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(redefined && helper && env->IsSameObject(redefined, renderer)) {
        class_patch::hand_back(jvmti, prefix_calm(data, static_cast<size_t>(length)), new_length, new_data);
    }
}

void setup(JNIEnv* env) {
    tried = true;
    patcher = class_patch::create(env, on_class_file);

    if(patcher) {
        find_renderer(env);
    }

    if(!renderer) {
        return;
    }

    helper_name = jni_util::class_name(patcher, renderer) + "$NoHurtCam";
    helper = class_patch::native_helper(env, renderer, helper_name, {
        {"calm", kCalmSig, reinterpret_cast<void*>(native_calm)},
    });
    gate = class_patch::has_gate(env, helper);
    bool ok = helper && class_patch::retransform(env, patcher, renderer);
    helper = ok ? helper : nullptr;
    wraith_log << "[Wraith] No Hurt Cam: patched " << helper_name << "." << shake_method << " ok=" << ok << std::endl;
}

void update(JNIEnv* env, Module& module, bool) {
    if(!tried && Game::instance().minecraft()) {
        setup(env);
    }

    active = module.enabled && helper;
    class_patch::set_gate(env, helper, active);
}
}
}
