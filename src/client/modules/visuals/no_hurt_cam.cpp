#include "../module.h"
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

uint16_t read_u2(const unsigned char* data, size_t pos) {
    return static_cast<uint16_t>(data[pos] << 8 | data[pos + 1]);
}

uint32_t read_u4(const unsigned char* data, size_t pos) {
    return static_cast<uint32_t>(read_u2(data, pos)) << 16 | read_u2(data, pos + 2);
}

size_t skip_attributes(const unsigned char* data, size_t pos) {
    uint16_t count = read_u2(data, pos);
    pos += 2;

    for(int i = 0; i < count; i++) {
        pos += 6 + read_u4(data, pos + 2);
    }

    return pos;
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
    uint16_t pool_count = read_u2(data, 8);
    std::vector<std::string> strings(pool_count);
    size_t pos = 10;

    for(int i = 1; i < pool_count; i++) {
        uint8_t tag = data[pos];

        if(tag == 1) {
            uint16_t len = read_u2(data, pos + 1);
            strings[i].assign(reinterpret_cast<const char*>(data + pos + 3), len);
            pos += 3 + len;
            continue;
        }

        switch(tag) {
        case 7:
        case 8:
        case 16:
        case 19:
        case 20:
            pos += 3;
            break;
        case 15:
            pos += 4;
            break;
        case 5:
        case 6:
            pos += 9;
            i++;
            break;
        default:
            pos += 5;
            break;
        }
    }

    pos += 6;
    pos += 2 + read_u2(data, pos) * 2;
    uint16_t field_count = read_u2(data, pos);
    pos += 2;

    for(int i = 0; i < field_count; i++) {
        pos = skip_attributes(data, pos + 6);
    }

    uint16_t method_count = read_u2(data, pos);
    size_t code_pos = 0;
    pos += 2;

    for(int i = 0; i < method_count && !code_pos; i++) {
        bool target = strings[read_u2(data, pos + 2)] == shake_method && strings[read_u2(data, pos + 4)] == "(F)V";
        size_t attribute = pos + 8;
        pos = skip_attributes(data, pos + 6);

        while(target && attribute < pos && !code_pos) {
            code_pos = strings[read_u2(data, attribute)] == "Code" ? attribute : 0;
            attribute += 6 + read_u4(data, attribute + 2);
        }
    }

    if(!code_pos) {
        return {};
    }

    size_t code_end = code_pos + 6 + read_u4(data, code_pos + 2);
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

    std::vector<unsigned char> stubbed = stub_shake_method(data, static_cast<size_t>(length));
    unsigned char* buf = nullptr;

    if(stubbed.empty() || jvmti->Allocate(static_cast<jlong>(stubbed.size()), &buf) != JVMTI_ERROR_NONE) {
        return;
    }

    std::memcpy(buf, stubbed.data(), stubbed.size());
    *new_length = static_cast<jint>(stubbed.size());
    *new_data = buf;
}

void update(JNIEnv* env, Module& module, bool playing) {
    if(failed || module.enabled == patched) {
        return;
    }

    if(!patcher) {
        JavaVM* vm = nullptr;
        env->GetJavaVM(&vm);
        vm->GetEnv(reinterpret_cast<void**>(&patcher), JVMTI_VERSION_1_2);
    }

    jvmtiCapabilities capabilities = {};
    capabilities.can_retransform_classes = 1;
    capabilities.can_get_bytecodes = 1;
    jvmtiEventCallbacks callbacks = {};
    callbacks.ClassFileLoadHook = on_class_file;
    failed = !patcher || patcher->AddCapabilities(&capabilities) != JVMTI_ERROR_NONE ||
             patcher->SetEventCallbacks(&callbacks, sizeof(callbacks)) != JVMTI_ERROR_NONE;

    if(!failed && !renderer) {
        find_renderer(env);
        failed = !renderer;
    }

    if(failed) {
        return;
    }

    want_stub = module.enabled;
    patcher->SetEventNotificationMode(JVMTI_ENABLE, JVMTI_EVENT_CLASS_FILE_LOAD_HOOK, nullptr);
    failed = patcher->RetransformClasses(1, &renderer) != JVMTI_ERROR_NONE;
    patcher->SetEventNotificationMode(JVMTI_DISABLE, JVMTI_EVENT_CLASS_FILE_LOAD_HOOK, nullptr);
    jni_util::clear(env);
    patched = module.enabled;
}
}
}
