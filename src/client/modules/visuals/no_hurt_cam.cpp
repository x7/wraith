#include "../module.h"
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

jvmtiEnv* patcher = nullptr;
jclass renderer = nullptr;
std::string shake_method;
bool failed = false;
bool patched = false;
bool want_stub = false;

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

        while(cls && !find_shake_method(env, cls)) {
            jclass parent = env->GetSuperclass(cls);
            env->DeleteLocalRef(cls);
            cls = parent;
        }

        jni_util::clear(env);
        jni_util::drop(env, {cls, value});

        if(renderer) {
            break;
        }
    }

    env->DeleteLocalRef(minecraft_class);
}

std::vector<unsigned char> stub_shake_method(const unsigned char* data, size_t length) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, shake_method, "(F)V", info);

    if(!code_pos) {
        return {};
    }

    size_t code_end = code_pos + 6 + class_patch::read_u4(data, code_pos + 2);
    std::vector<unsigned char> just_return = {
        data[code_pos], data[code_pos + 1], 0, 0, 0, 13,
        0, 0, data[code_pos + 8], data[code_pos + 9],
        0, 0, 0, 1, 0xB1,
        0, 0, 0, 0
    };
    std::vector<unsigned char> result(data, data + code_pos);
    result.insert(result.end(), just_return.begin(), just_return.end());
    result.insert(result.end(), data + code_end, data + length);

    return result;
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(!want_stub || !redefined || !env->IsSameObject(redefined, renderer)) {
        return;
    }

    class_patch::hand_back(jvmti, stub_shake_method(data, static_cast<size_t>(length)), new_length, new_data);
}

void update(JNIEnv* env, Module& module, bool playing) {
    if(failed || module.enabled == patched) {
        return;
    }

    patcher = patcher ? patcher : class_patch::create(env, on_class_file);
    failed = !patcher;

    if(!failed && !renderer) {
        find_renderer(env);
        failed = !renderer;
    }

    if(failed) {
        return;
    }

    want_stub = module.enabled;
    failed = !class_patch::retransform(env, patcher, renderer);
    patched = module.enabled;
}
}
}
