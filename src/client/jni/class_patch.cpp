#include "class_patch.h"
#include "jni_util.h"

#include <cstring>

namespace wraith::class_patch {
namespace {
size_t skip_attributes(const unsigned char* data, size_t pos) {
    uint16_t count = read_u2(data, pos);
    pos += 2;

    for(int i = 0; i < count; i++) {
        pos += 6 + read_u4(data, pos + 2);
    }

    return pos;
}
}

uint16_t read_u2(const unsigned char* data, size_t pos) {
    return static_cast<uint16_t>(data[pos] << 8 | data[pos + 1]);
}

uint32_t read_u4(const unsigned char* data, size_t pos) {
    return static_cast<uint32_t>(read_u2(data, pos)) << 16 | read_u2(data, pos + 2);
}

void put_u2(std::vector<unsigned char>& out, uint16_t value) {
    out.push_back(static_cast<unsigned char>(value >> 8));
    out.push_back(static_cast<unsigned char>(value));
}

void put_u4(std::vector<unsigned char>& out, uint32_t value) {
    put_u2(out, static_cast<uint16_t>(value >> 16));
    put_u2(out, static_cast<uint16_t>(value));
}

size_t find_code(const unsigned char* data, const std::string& name, const std::string& sig, ClassInfo& info) {
    info.major = read_u2(data, 6);
    info.pool_count = read_u2(data, 8);
    info.strings.assign(info.pool_count, "");
    size_t pos = 10;

    for(int i = 1; i < info.pool_count; i++) {
        uint8_t tag = data[pos];

        if(tag == 1) {
            uint16_t len = read_u2(data, pos + 1);
            info.strings[i].assign(reinterpret_cast<const char*>(data + pos + 3), len);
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

    info.pool_end = pos;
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
        bool target = info.strings[read_u2(data, pos + 2)] == name && info.strings[read_u2(data, pos + 4)] == sig;
        size_t attribute = pos + 8;
        pos = skip_attributes(data, pos + 6);

        while(target && attribute < pos && !code_pos) {
            code_pos = info.strings[read_u2(data, attribute)] == "Code" ? attribute : 0;
            attribute += 6 + read_u4(data, attribute + 2);
        }
    }

    return code_pos;
}

jvmtiEnv* create(JNIEnv* env, jvmtiEventClassFileLoadHook hook) {
    JavaVM* vm = nullptr;
    jvmtiEnv* jvmti = nullptr;
    env->GetJavaVM(&vm);

    if(!vm || vm->GetEnv(reinterpret_cast<void**>(&jvmti), JVMTI_VERSION_1_2) != JNI_OK) {
        return nullptr;
    }

    jvmtiCapabilities capabilities = {};
    capabilities.can_retransform_classes = 1;
    capabilities.can_get_bytecodes = 1;
    jvmtiEventCallbacks callbacks = {};
    callbacks.ClassFileLoadHook = hook;
    bool ready = jvmti->AddCapabilities(&capabilities) == JVMTI_ERROR_NONE &&
                 jvmti->SetEventCallbacks(&callbacks, sizeof(callbacks)) == JVMTI_ERROR_NONE;

    if(!ready) {
        jvmti->DisposeEnvironment();

        return nullptr;
    }

    return jvmti;
}

bool retransform(JNIEnv* env, jvmtiEnv* jvmti, jclass cls) {
    jvmti->SetEventNotificationMode(JVMTI_ENABLE, JVMTI_EVENT_CLASS_FILE_LOAD_HOOK, nullptr);
    bool ok = jvmti->RetransformClasses(1, &cls) == JVMTI_ERROR_NONE;
    jvmti->SetEventNotificationMode(JVMTI_DISABLE, JVMTI_EVENT_CLASS_FILE_LOAD_HOOK, nullptr);
    jni_util::clear(env);

    return ok;
}

void hand_back(jvmtiEnv* jvmti, const std::vector<unsigned char>& bytes, jint* new_length, unsigned char** new_data) {
    unsigned char* buf = nullptr;

    if(bytes.empty() || jvmti->Allocate(static_cast<jlong>(bytes.size()), &buf) != JVMTI_ERROR_NONE) {
        return;
    }

    std::memcpy(buf, bytes.data(), bytes.size());
    *new_length = static_cast<jint>(bytes.size());
    *new_data = buf;
}
}
