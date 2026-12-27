#pragma once

#include <cstdint>
#include <functional>
#include <jni.h>
#include <jvmti.h>
#include <string>
#include <vector>

namespace wraith::class_patch {
inline const std::string kOperationClass = "com/llamalad7/mixinextras/injector/wrapoperation/Operation";

struct ClassInfo {
    uint16_t major = 0;
    uint16_t pool_count = 0;
    size_t pool_end = 0;
    std::vector<std::string> strings;
    std::vector<size_t> offsets;
};

struct Instruction {
    size_t pc = 0;
    unsigned char op = 0;
    unsigned char prev = 0;
    unsigned char next = 0;
    std::string owner;
    std::string name;
    std::string desc;
    double number = 0.0;
};

class ClassWriter {
public:
    explicit ClassWriter(uint16_t first_index = 1);

    uint16_t utf8(const std::string& text);
    uint16_t class_ref(const std::string& name);
    uint16_t method_ref(uint16_t owner, const std::string& name, const std::string& desc);
    uint16_t field_ref(uint16_t owner, const std::string& name, const std::string& desc);
    void add_field(const std::string& name, const std::string& desc, uint16_t access);
    void add_method(const std::string& name, const std::string& desc, uint16_t max_stack, uint16_t max_locals,
        const std::vector<uint8_t>& code, uint16_t access = 0x0001);
    void add_native(const std::string& name, const std::string& desc);
    std::vector<uint8_t> finish(uint16_t this_class, uint16_t super_class, uint16_t major = 52);
    std::vector<uint8_t> extend(const unsigned char* data, size_t length, const ClassInfo& info) const;

    size_t pool_size() const {
        return pool.size();
    }

private:
    uint16_t member_ref(uint8_t tag, uint16_t owner, const std::string& name, const std::string& desc);

    std::vector<uint8_t> pool;
    std::vector<uint8_t> fields;
    std::vector<uint8_t> methods;
    uint16_t pool_count;
    uint16_t field_count = 0;
    uint16_t method_count = 0;
};

struct Native {
    const char* name;
    const char* sig;
    void* fn;
};

struct FoundMethod {
    jclass cls = nullptr;
    std::string name;
    std::string sig;
    std::vector<Instruction> code;
};

uint16_t read_u2(const unsigned char* data, size_t pos);
uint32_t read_u4(const unsigned char* data, size_t pos);
void put_u2(std::vector<unsigned char>& out, uint16_t value);
void put_u4(std::vector<unsigned char>& out, uint32_t value);

size_t read_pool(const unsigned char* data, size_t pos, uint16_t count, ClassInfo& info);
size_t find_code(const unsigned char* data, const std::string& name, const std::string& sig, ClassInfo& info);
size_t instruction_length(const unsigned char* code, size_t pc);
std::vector<Instruction> decode(const unsigned char* pool, const ClassInfo& info, const unsigned char* code, size_t length);
std::vector<Instruction> decode_method(const unsigned char* data, const ClassInfo& info, size_t code_pos);
std::vector<Instruction> live_code(jvmtiEnv* jvmti, jclass cls, jmethodID method);
unsigned char consumer_of(const std::vector<Instruction>& code, size_t i);
using SigCheck = std::function<bool(const std::string& sig)>;
using CodeCheck = bool (*)(const std::vector<Instruction>& code);

FoundMethod find_minecraft_method(JNIEnv* env, jvmtiEnv* jvmti, const std::string& sig, CodeCheck matches);
FoundMethod find_minecraft_method(JNIEnv* env, jvmtiEnv* jvmti, bool (*sig_ok)(const std::string& sig), CodeCheck matches);
FoundMethod find_loaded_method(JNIEnv* env, jvmtiEnv* jvmti, const std::string& sig, CodeCheck matches);
void put_instruction(std::vector<unsigned char>& bytes, size_t pos, unsigned char op, uint16_t index);
std::vector<unsigned char> insert_prefix(const unsigned char* data, size_t length, const ClassInfo& info, size_t code_pos, ClassWriter& pool,
    const std::vector<uint8_t>& prefix, uint16_t prefix_stack);

jvmtiEnv* create(JNIEnv* env, jvmtiEventClassFileLoadHook hook);
bool retransform(JNIEnv* env, jvmtiEnv* jvmti, jclass cls);
void hand_back(jvmtiEnv* jvmti, const std::vector<unsigned char>& bytes, jint* new_length, unsigned char** new_data);
jclass define_class(JNIEnv* env, jclass anchor, const std::string& name, const std::vector<uint8_t>& bytes);
jclass native_helper(JNIEnv* env, jclass anchor, const std::string& name, const std::vector<Native>& natives);
bool has_gate(JNIEnv* env, jclass helper);
void set_gate(JNIEnv* env, jclass helper, bool on);
std::vector<uint8_t> gated(ClassWriter& pool, const std::string& helper_name, const std::vector<uint8_t>& prefix);
}
