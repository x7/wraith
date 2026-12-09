#pragma once

#include <cstdint>
#include <jni.h>
#include <jvmti.h>
#include <string>
#include <vector>

namespace wraith::class_patch {
struct ClassInfo {
    uint16_t major = 0;
    uint16_t pool_count = 0;
    size_t pool_end = 0;
    std::vector<std::string> strings;
};

uint16_t read_u2(const unsigned char* data, size_t pos);
uint32_t read_u4(const unsigned char* data, size_t pos);
void put_u2(std::vector<unsigned char>& out, uint16_t value);
void put_u4(std::vector<unsigned char>& out, uint32_t value);

size_t find_code(const unsigned char* data, const std::string& name, const std::string& sig, ClassInfo& info);

jvmtiEnv* create(JNIEnv* env, jvmtiEventClassFileLoadHook hook);
bool retransform(JNIEnv* env, jvmtiEnv* jvmti, jclass cls);
void hand_back(jvmtiEnv* jvmti, const std::vector<unsigned char>& bytes, jint* new_length, unsigned char** new_data);
}
