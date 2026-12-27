#include "class_patch.h"
#include "game.h"
#include "jni_util.h"

#include <algorithm>
#include <cstring>

namespace wraith::class_patch {
namespace {
const char* kGateField = "on";
const std::string kModifierPrefix = "modifyExpressionValue$";
constexpr size_t kModifierReach = 4;

bool shift_first_frame(std::vector<unsigned char>& frames) {
    uint8_t tag = frames[0];

    if(tag < 128) {
        bool shifted = tag != 0 && tag != 64;
        frames[0] = shifted ? tag - 1 : tag;

        return shifted;
    }

    uint16_t delta = read_u2(frames.data(), 1);

    if(tag < 247 || delta == 0) {
        return false;
    }

    frames[1] = static_cast<unsigned char>((delta - 1) >> 8);
    frames[2] = static_cast<unsigned char>(delta - 1);

    return true;
}

size_t shift_types(std::vector<unsigned char>& frames, size_t pos, int count, uint16_t by) {
    for(int idx = 0; idx < count && pos < frames.size(); idx++) {
        uint8_t tag = frames[pos];

        if(tag == 8) {
            uint16_t offset = read_u2(frames.data(), pos + 1) + by;
            frames[pos + 1] = static_cast<unsigned char>(offset >> 8);
            frames[pos + 2] = static_cast<unsigned char>(offset);
        }

        pos += tag == 7 || tag == 8 ? 3 : 1;
    }

    return pos;
}

size_t shift_full_frame(std::vector<unsigned char>& frames, size_t pos, uint16_t by) {
    pos = shift_types(frames, pos + 5, read_u2(frames.data(), pos + 3), by);

    return shift_types(frames, pos + 2, read_u2(frames.data(), pos), by);
}

size_t shift_frame(std::vector<unsigned char>& frames, size_t pos, uint16_t by) {
    uint8_t tag = frames[pos];

    if(tag < 64) {
        return pos + 1;
    }

    if(tag < 128) {
        return shift_types(frames, pos + 1, 1, by);
    }

    if(tag == 247) {
        return shift_types(frames, pos + 3, 1, by);
    }

    if(tag == 255) {
        return shift_full_frame(frames, pos, by);
    }

    return shift_types(frames, pos + 3, tag > 251 ? tag - 251 : 0, by);
}

void shift_uninitialized(std::vector<unsigned char>& frames, uint16_t by) {
    size_t pos = 0;

    while(pos < frames.size()) {
        pos = shift_frame(frames, pos, by);
    }
}

uint16_t entry_u2(const unsigned char* pool, const ClassInfo& info, uint16_t index, size_t at) {
    return read_u2(pool, info.offsets[index] + at);
}

double pool_number(const unsigned char* pool, const ClassInfo& info, uint16_t index) {
    size_t pos = info.offsets[index];

    if(pool[pos] == 3) {
        return static_cast<int32_t>(read_u4(pool, pos + 1));
    }

    if(pool[pos] == 4) {
        uint32_t raw = read_u4(pool, pos + 1);
        float single = 0.0f;
        std::memcpy(&single, &raw, sizeof(single));

        return single;
    }

    if(pool[pos] != 6) {
        return 0.0;
    }

    uint64_t bits = static_cast<uint64_t>(read_u4(pool, pos + 1)) << 32 | read_u4(pool, pos + 5);
    double value = 0.0;
    std::memcpy(&value, &bits, sizeof(value));

    return value;
}

std::string pool_string(const unsigned char* pool, const ClassInfo& info, uint16_t index) {
    size_t pos = info.offsets[index];

    return pool[pos] == 8 ? info.strings[read_u2(pool, pos + 1)] : "";
}

void read_member(const unsigned char* pool, const ClassInfo& info, uint16_t index, Instruction& ins) {
    uint16_t cls = entry_u2(pool, info, index, 1);
    uint16_t name_and_type = entry_u2(pool, info, index, 3);
    ins.owner = info.strings[entry_u2(pool, info, cls, 1)];
    ins.name = info.strings[entry_u2(pool, info, name_and_type, 1)];
    ins.desc = info.strings[entry_u2(pool, info, name_and_type, 3)];
}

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

void ClassWriter::add_native(const std::string& name, const std::string& desc) {
    put_u2(methods, 0x0109);
    put_u2(methods, utf8(name));
    put_u2(methods, utf8(desc));
    put_u2(methods, 0);
    method_count++;
}

std::vector<uint8_t> ClassWriter::finish(uint16_t this_class, uint16_t super_class, uint16_t major) {
    std::vector<uint8_t> bytes;
    put_u4(bytes, 0xCAFEBABE);
    put_u2(bytes, 0);
    put_u2(bytes, major);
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

std::vector<Instruction> decode(const unsigned char* pool, const ClassInfo& info, const unsigned char* code, size_t length) {
    std::vector<Instruction> list;
    unsigned char prev = 0;

    for(size_t pc = 0; pc < length; pc += instruction_length(code, pc)) {
        Instruction ins;
        ins.pc = pc;
        ins.op = code[pc];
        ins.prev = prev;
        size_t next = pc + instruction_length(code, pc);
        ins.next = next < length ? code[next] : 0;
        prev = ins.op;

        if(ins.op == 0x10) {
            ins.number = static_cast<int8_t>(code[pc + 1]);
        }

        if(ins.op == 0x11) {
            ins.number = static_cast<int16_t>(read_u2(code, pc + 1));
        }

        if(ins.op == 0x14) {
            ins.number = pool_number(pool, info, read_u2(code, pc + 1));
        }

        if(ins.op == 0x12 || ins.op == 0x13) {
            uint16_t index = ins.op == 0x12 ? code[pc + 1] : read_u2(code, pc + 1);
            ins.name = pool_string(pool, info, index);
            ins.number = pool_number(pool, info, index);
        }

        if(ins.op >= 0xB2 && ins.op <= 0xB9) {
            read_member(pool, info, read_u2(code, pc + 1), ins);
        }

        list.push_back(ins);
    }

    return list;
}

std::vector<Instruction> decode_method(const unsigned char* data, const ClassInfo& info, size_t code_pos) {
    return decode(data, info, data + code_pos + 14, read_u4(data, code_pos + 10));
}

std::vector<Instruction> live_code(jvmtiEnv* jvmti, jclass cls, jmethodID method) {
    jint count = 0;
    jint size = 0;
    jint length = 0;
    unsigned char* pool = nullptr;
    unsigned char* code = nullptr;

    if(jvmti->GetConstantPool(cls, &count, &size, &pool) != JVMTI_ERROR_NONE) {
        return {};
    }

    std::vector<Instruction> list;

    if(jvmti->GetBytecodes(method, &length, &code) == JVMTI_ERROR_NONE) {
        ClassInfo info;
        read_pool(pool, 0, static_cast<uint16_t>(count), info);
        list = decode(pool, info, code, static_cast<size_t>(length));
        jni_util::jfree(jvmti, code);
    }

    jni_util::jfree(jvmti, pool);

    return list;
}

unsigned char consumer_of(const std::vector<Instruction>& code, size_t i) {
    size_t next = i + 1;

    for(size_t idx = next; idx < code.size() && idx < next + kModifierReach; idx++) {
        if(code[idx].name.rfind(kModifierPrefix, 0) == 0) {
            next = idx + 1;
        }
    }

    return next < code.size() ? code[next].op : 0;
}

FoundMethod declared_method(JNIEnv* env, jvmtiEnv* jvmti, jclass cls, const SigCheck& sig_ok, CodeCheck matches) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, cls)) {
        std::vector<Instruction> code = sig_ok(method.sig) && !(method.mods & jni_util::kNoBody) ? live_code(jvmti, cls, method.id) : std::vector<Instruction>();

        if(!code.empty() && matches(code)) {
            return {static_cast<jclass>(env->NewLocalRef(cls)), method.name, method.sig, code};
        }
    }

    return {};
}

SigCheck exact_sig(const std::string& sig) {
    return [sig](const std::string& candidate) {
        return candidate == sig;
    };
}

FoundMethod method_in(JNIEnv* env, jvmtiEnv* jvmti, jclass start, const SigCheck& sig_ok, CodeCheck matches) {
    FoundMethod found;
    jni_util::walk_hierarchy(env, start, [&](jclass cls) {
        found = declared_method(env, jvmti, cls, sig_ok, matches);

        return found.cls != nullptr;
    });

    return found;
}

FoundMethod minecraft_method(JNIEnv* env, jvmtiEnv* jvmti, const SigCheck& sig_ok, CodeCheck matches) {
    jobject minecraft = Game::instance().minecraft();

    if(!minecraft) {
        return {};
    }

    jclass minecraft_class = env->GetObjectClass(minecraft);
    FoundMethod found;

    for(const jni_util::FieldInfo& field : jni_util::fields_of(jvmti, minecraft_class)) {
        bool game_object = !found.cls && field.sig[0] == 'L' && field.sig.rfind("Ljava/", 0) != 0;
        jobject value = game_object ? env->GetObjectField(minecraft, field.id) : nullptr;
        jclass value_class = value ? env->GetObjectClass(value) : nullptr;

        if(value_class) {
            found = method_in(env, jvmti, value_class, sig_ok, matches);
        }

        jni_util::drop(env, {value_class, value});
    }

    env->DeleteLocalRef(minecraft_class);

    return found;
}

FoundMethod find_minecraft_method(JNIEnv* env, jvmtiEnv* jvmti, const std::string& sig, CodeCheck matches) {
    return minecraft_method(env, jvmti, exact_sig(sig), matches);
}

FoundMethod find_minecraft_method(JNIEnv* env, jvmtiEnv* jvmti, bool (*sig_ok)(const std::string& sig), CodeCheck matches) {
    return minecraft_method(env, jvmti, sig_ok, matches);
}

bool platform_class(const std::string& name) {
    for(const char* prefix : {"java/", "javax/", "jdk/", "sun/", "com/sun/", "["}) {
        if(name.rfind(prefix, 0) == 0) {
            return true;
        }
    }

    return false;
}

FoundMethod find_loaded_method(JNIEnv* env, jvmtiEnv* jvmti, const std::string& sig, CodeCheck matches) {
    jint count = 0;
    jclass* classes = nullptr;
    FoundMethod found;

    if(jvmti->GetLoadedClasses(&count, &classes) != JVMTI_ERROR_NONE) {
        return found;
    }

    for(jint i = 0; i < count; i++) {
        if(!found.cls && !platform_class(jni_util::class_name(jvmti, classes[i]))) {
            found = declared_method(env, jvmti, classes[i], exact_sig(sig), matches);
        }

        env->DeleteLocalRef(classes[i]);
    }

    jni_util::jfree(jvmti, classes);

    return found;
}

void put_instruction(std::vector<unsigned char>& bytes, size_t pos, unsigned char op, uint16_t index) {
    bytes[pos] = op;
    bytes[pos + 1] = static_cast<unsigned char>(index >> 8);
    bytes[pos + 2] = static_cast<unsigned char>(index);
}

std::vector<unsigned char> insert_prefix(const unsigned char* data, size_t length, const ClassInfo& info, size_t code_pos, ClassWriter& pool,
    const std::vector<uint8_t>& code, uint16_t prefix_stack) {
    std::vector<uint8_t> prefix((4 - code.size() % 4) % 4, 0x00);
    prefix.insert(prefix.end(), code.begin(), code.end());
    uint8_t prefix_length = static_cast<uint8_t>(prefix.size());
    auto stack_map_name = std::find(info.strings.begin(), info.strings.end(), "StackMapTable");
    uint16_t stack_map_index = stack_map_name != info.strings.end() ? static_cast<uint16_t>(stack_map_name - info.strings.begin()) : pool.utf8("StackMapTable");

    size_t pos = code_pos + 6;
    uint32_t code_length = read_u4(data, pos + 4);
    size_t handlers_pos = pos + 8 + code_length;
    uint16_t handler_count = read_u2(data, handlers_pos);
    size_t attributes_pos = handlers_pos + 2 + handler_count * 8;
    uint16_t attribute_count = read_u2(data, attributes_pos);
    std::vector<unsigned char> old_frames;
    uint16_t frame_count = 1;
    size_t attribute = attributes_pos + 2;

    for(int i = 0; i < attribute_count; i++) {
        uint32_t size = read_u4(data, attribute + 2);

        if(info.strings[read_u2(data, attribute)] == "StackMapTable") {
            frame_count += read_u2(data, attribute + 6);
            old_frames.assign(data + attribute + 8, data + attribute + 6 + size);
        }

        attribute += 6 + size;
    }

    if(!old_frames.empty() && !shift_first_frame(old_frames)) {
        return {};
    }

    shift_uninitialized(old_frames, prefix_length);

    std::vector<unsigned char> body;
    put_u2(body, std::max<uint16_t>(read_u2(data, pos), prefix_stack));
    put_u2(body, read_u2(data, pos + 2));
    put_u4(body, code_length + prefix_length);
    body.insert(body.end(), prefix.begin(), prefix.end());
    body.insert(body.end(), data + pos + 8, data + handlers_pos);
    put_u2(body, handler_count);

    for(int i = 0; i < handler_count; i++) {
        size_t handler = handlers_pos + 2 + i * 8;
        put_u2(body, read_u2(data, handler) + prefix_length);
        put_u2(body, read_u2(data, handler + 2) + prefix_length);
        put_u2(body, read_u2(data, handler + 4) + prefix_length);
        put_u2(body, read_u2(data, handler + 6));
    }

    bool needs_frames = info.major >= 50;
    put_u2(body, needs_frames ? 1 : 0);

    if(needs_frames) {
        put_u2(body, stack_map_index);
        put_u4(body, static_cast<uint32_t>(3 + old_frames.size()));
        put_u2(body, frame_count);
        body.push_back(prefix_length);
        body.insert(body.end(), old_frames.begin(), old_frames.end());
    }

    size_t shift = pool.pool_size();
    size_t code_end = code_pos + 6 + read_u4(data, code_pos + 2);
    std::vector<unsigned char> sized;
    put_u4(sized, static_cast<uint32_t>(body.size()));
    sized.insert(sized.end(), body.begin(), body.end());
    std::vector<unsigned char> result = pool.extend(data, length, info);
    result.erase(result.begin() + code_pos + 2 + shift, result.begin() + code_end + shift);
    result.insert(result.begin() + code_pos + 2 + shift, sized.begin(), sized.end());

    return result;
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
jclass define_class(JNIEnv* env, jclass anchor, const std::string& name, const std::vector<uint8_t>& bytes) {
    jclass cls = jni_util::load_class(env, anchor, name);

    if(!cls) {
        jobject loader = jni_util::class_loader(env, anchor);
        cls = env->DefineClass(name.c_str(), loader, reinterpret_cast<const jbyte*>(bytes.data()), static_cast<jsize>(bytes.size()));
        cls = jni_util::clear(env) ? nullptr : cls;
        jni_util::drop(env, {loader});
    }

    jclass global = cls ? static_cast<jclass>(env->NewGlobalRef(cls)) : nullptr;
    jni_util::drop(env, {cls});

    return global;
}

jclass native_helper(JNIEnv* env, jclass anchor, const std::string& name, const std::vector<Native>& natives) {
    ClassWriter writer;
    uint16_t this_class = writer.class_ref(name);
    uint16_t super_class = writer.class_ref("java/lang/Object");
    std::vector<JNINativeMethod> methods;

    writer.add_field(kGateField, "Z", 0x0009);

    for(const Native& native : natives) {
        writer.add_native(native.name, native.sig);
        methods.push_back({const_cast<char*>(native.name), const_cast<char*>(native.sig), native.fn});
    }

    jclass cls = define_class(env, anchor, name, writer.finish(this_class, super_class));

    if(!cls) {
        return nullptr;
    }

    if(env->RegisterNatives(cls, methods.data(), static_cast<jint>(methods.size())) == JNI_OK && !jni_util::clear(env)) {
        return cls;
    }

    env->DeleteGlobalRef(cls);

    return nullptr;
}

namespace {
jfieldID gate_field(JNIEnv* env, jclass helper) {
    jfieldID fid = helper ? env->GetStaticFieldID(helper, kGateField, "Z") : nullptr;

    return jni_util::clear(env) ? nullptr : fid;
}
}

bool has_gate(JNIEnv* env, jclass helper) {
    return gate_field(env, helper) != nullptr;
}

void set_gate(JNIEnv* env, jclass helper, bool on) {
    jfieldID fid = gate_field(env, helper);

    if(fid) {
        env->SetStaticBooleanField(helper, fid, on ? JNI_TRUE : JNI_FALSE);
    }
}

std::vector<uint8_t> gated(ClassWriter& pool, const std::string& helper_name, const std::vector<uint8_t>& prefix) {
    uint16_t gate_ref = pool.field_ref(pool.class_ref(helper_name), kGateField, "Z");
    uint16_t skip = static_cast<uint16_t>(prefix.size() + 3);
    std::vector<uint8_t> code = {
        0xB2, static_cast<uint8_t>(gate_ref >> 8), static_cast<uint8_t>(gate_ref),
        0x99, static_cast<uint8_t>(skip >> 8), static_cast<uint8_t>(skip),
    };
    code.insert(code.end(), prefix.begin(), prefix.end());

    return code;
}
}
