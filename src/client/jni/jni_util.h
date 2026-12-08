#pragma once

#include <jni.h>
#include <jvmti.h>
#include <initializer_list>
#include <string>
#include <vector>

namespace wraith::jni_util {
constexpr jint kStatic = 0x0008;

struct FieldInfo {
    jfieldID id;
    std::string name;
    std::string sig;
    jint mods;
};

struct MethodInfo {
    jmethodID id;
    std::string name;
    std::string sig;
    jint mods;
};

jvmtiEnv* jvmti(JNIEnv* env);
void shutdown();

bool clear(JNIEnv* env);
void jfree(jvmtiEnv* jvmti, void* ptr);
void drop(JNIEnv* env, std::initializer_list<jobject> refs);

std::vector<FieldInfo> fields_of(jvmtiEnv* jvmti, jclass cls, bool instance_only = true);
std::vector<MethodInfo> methods_of(jvmtiEnv* jvmti, jclass cls);
std::vector<const char*> candidate_names(const char* const* names);

jfieldID field_id(JNIEnv* env, jclass cls, const char* name, const char* sig);
jmethodID method_id(JNIEnv* env, jclass cls, const char* name, const char* sig);

std::string strip_sig(const char* sig);
std::string class_name(jvmtiEnv* jvmti, jclass cls);
}
