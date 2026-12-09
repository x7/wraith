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

ClassWriter::ClassWriter(uint16_t first_index) : pool_count(first_index) {
}

uint16_t ClassWriter::utf8(const std::string& text) {
    pool.push_back(0x01);
    put_u2(pool, static_cast<uint16_t>(text.size()));
    pool.insert(pool.end(), text.begin(), text.end());

    return pool_count++;
}

uint16_t ClassWriter::class_ref(const std::string& name) {
    uint16_t name_id = utf8(name);
    pool.push_back(0x07);
    put_u2(pool, name_id);

    return pool_count++;
}

uint16_t ClassWriter::member_ref(uint8_t tag, uint16_t owner, const std::string& name, const std::string& desc) {
    uint16_t name_id = utf8(name);
    uint16_t desc_id = utf8(desc);
    pool.push_back(0x0C);
    put_u2(pool, name_id);
    put_u2(pool, desc_id);
    uint16_t name_and_type = pool_count++;

    pool.push_back(tag);
    put_u2(pool, owner);
    put_u2(pool, name_and_type);

    return pool_count++;
}

uint16_t ClassWriter::method_ref(uint16_t owner, const std::string& name, const std::string& desc) {
    return member_ref(0x0A, owner, name, desc);
}

uint16_t ClassWriter::field_ref(uint16_t owner, const std::string& name, const std::string& desc) {
    return member_ref(0x09, owner, name, desc);
}

void ClassWriter::add_field(const std::string& name, const std::string& desc, uint16_t access) {
    put_u2(fields, access);
    put_u2(fields, utf8(name));
    put_u2(fields, utf8(desc));
    put_u2(fields, 0);
    field_count++;
}

void ClassWriter::add_method(const std::string& name, const std::string& desc, uint16_t max_stack, uint16_t max_locals,
    const std::vector<uint8_t>& code, uint16_t access) {
    put_u2(methods, access);
    put_u2(methods, utf8(name));
    put_u2(methods, utf8(desc));
    put_u2(methods, 1);
    put_u2(methods, utf8("Code"));
    put_u4(methods, static_cast<uint32_t>(12 + code.size()));
    put_u2(methods, max_stack);
    put_u2(methods, max_locals);
    put_u4(methods, static_cast<uint32_t>(code.size()));
    methods.insert(methods.end(), code.begin(), code.end());
    put_u2(methods, 0);
    put_u2(methods, 0);
    method_count++;
}

std::vector<uint8_t> ClassWriter::finish(uint16_t this_class, uint16_t super_class) {
    std::vector<uint8_t> bytes;
    put_u4(bytes, 0xCAFEBABE);
    put_u4(bytes, 0x00000034);
    put_u2(bytes, pool_count);
    bytes.insert(bytes.end(), pool.begin(), pool.end());
    put_u2(bytes, 0x0021);
    put_u2(bytes, this_class);
    put_u2(bytes, super_class);
    put_u2(bytes, 0);
    put_u2(bytes, field_count);
    bytes.insert(bytes.end(), fields.begin(), fields.end());
    put_u2(bytes, method_count);
    bytes.insert(bytes.end(), methods.begin(), methods.end());
    put_u2(bytes, 0);

    return bytes;
}

std::vector<uint8_t> ClassWriter::extend(const unsigned char* data, size_t length, const ClassInfo& info) const {
    std::vector<uint8_t> result(data, data + 8);
    put_u2(result, pool_count);
    result.insert(result.end(), data + 10, data + info.pool_end);
    result.insert(result.end(), pool.begin(), pool.end());
    result.insert(result.end(), data + info.pool_end, data + length);

    return result;
}

size_t read_pool(const unsigned char* data, size_t pos, uint16_t count, ClassInfo& info) {
    info.pool_count = count;
    info.strings.assign(count, "");
    info.offsets.assign(count, 0);

    for(int i = 1; i < count; i++) {
        info.offsets[i] = pos;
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

    return pos;
}

size_t find_code(const unsigned char* data, const std::string& name, const std::string& sig, ClassInfo& info) {
    info.major = read_u2(data, 6);
    size_t pos = read_pool(data, 10, read_u2(data, 8), info) + 6;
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

size_t instruction_length(const unsigned char* code, size_t pc) {
    unsigned char op = code[pc];
    size_t pad = 3 - pc % 4;

    if(op == 0xAA) {
        int32_t low = static_cast<int32_t>(read_u4(code, pc + 1 + pad + 4));
        int32_t high = static_cast<int32_t>(read_u4(code, pc + 1 + pad + 8));

        return 1 + pad + 12 + static_cast<size_t>(high - low + 1) * 4;
    }

    if(op == 0xAB) {
        return 1 + pad + 8 + static_cast<size_t>(read_u4(code, pc + 1 + pad + 4)) * 8;
    }

    if(op == 0xC4) {
        return code[pc + 1] == 0x84 ? 6 : 4;
    }

    bool two = op == 0x10 || op == 0x12 || (op >= 0x15 && op <= 0x19) || (op >= 0x36 && op <= 0x3A) || op == 0xA9 || op == 0xBC;
    bool three = op == 0x11 || op == 0x13 || op == 0x14 || op == 0x84 || (op >= 0x99 && op <= 0xA8) || (op >= 0xB2 && op <= 0xB8) ||
                 op == 0xBB || op == 0xBD || op == 0xC0 || op == 0xC1 || op == 0xC6 || op == 0xC7;
    bool five = op == 0xB9 || op == 0xBA || op == 0xC8 || op == 0xC9;

    if(two) {
        return 2;
    }

    if(three) {
        return 3;
    }

    if(five) {
        return 5;
    }

    return op == 0xC5 ? 4 : 1;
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
    capabilities.can_get_constant_pool = 1;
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
