#pragma once

#include <jni.h>
#include <jvmti.h>
#include <initializer_list>
#include <string>
#include <vector>

namespace wraith::jni_util {
constexpr jint kStatic = 0x0008;
constexpr jint kNoBody = 0x0008 | 0x0100 | 0x0400;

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
void drop_global(JNIEnv* env, std::initializer_list<jobject> refs);

std::vector<FieldInfo> fields_of(jvmtiEnv* jvmti, jclass cls, bool instance_only = true);
std::vector<MethodInfo> methods_of(jvmtiEnv* jvmti, jclass cls);

jfieldID field_id(JNIEnv* env, jclass cls, const char* name, const char* sig);
std::vector<jfieldID> fields_of_type(JNIEnv* env, jclass cls, const std::string& sig);
jfieldID field_of_type(JNIEnv* env, jclass cls, const std::string& sig);
bool map_doubles(JNIEnv* env, jclass cls, jfieldID* out, int count);
jmethodID method_id(JNIEnv* env, jclass cls, const char* name, const char* sig);

std::string to_string(JNIEnv* env, jobject text);
std::string strip_sig(const char* sig);
bool one_object_param(const std::string& sig);
std::string class_name(jvmtiEnv* jvmti, jclass cls);
jclass base_class(JNIEnv* env, jobject object);
jobject class_loader(JNIEnv* env, jclass cls);
jclass load_class(JNIEnv* env, jclass owner, const std::string& name);

template<typename Visit> void walk_hierarchy(JNIEnv* env, jclass start, Visit visit) {
    jclass current = static_cast<jclass>(env->NewLocalRef(start));

    while(current) {
        jclass parent = env->GetSuperclass(current);
        bool done = !parent || visit(current);
        env->DeleteLocalRef(current);
        current = done ? nullptr : parent;

        if(done) {
            drop(env, {parent});
        }
    }
}

std::vector<std::string> class_chain(JNIEnv* env, jclass cls);
}
