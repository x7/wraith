#include "jni_util.h"

#include <algorithm>

namespace wraith::jni_util {
namespace {
jvmtiEnv* cached_jvmti = nullptr;

std::string take(jvmtiEnv* jvmti, char* text) {
    std::string value = text ? text : "";
    jfree(jvmti, text);

    return value;
}
}

jvmtiEnv* jvmti(JNIEnv* env) {
    if(cached_jvmti) {
        return cached_jvmti;
    }

    JavaVM* vm = nullptr;
    env->GetJavaVM(&vm);

    if(!vm || vm->GetEnv(reinterpret_cast<void**>(&cached_jvmti), JVMTI_VERSION_1_2) != JNI_OK) {
        cached_jvmti = nullptr;

        return nullptr;
    }

    jvmtiCapabilities capabilities{};
    capabilities.can_get_bytecodes = 1;
    capabilities.can_get_constant_pool = 1;
    cached_jvmti->AddCapabilities(&capabilities);

    return cached_jvmti;
}

void shutdown() {
    if(cached_jvmti) {
        cached_jvmti->DisposeEnvironment();
    }

    cached_jvmti = nullptr;
}

bool clear(JNIEnv* env) {
    if(!env->ExceptionCheck()) {
        return false;
    }

    env->ExceptionClear();

    return true;
}

void jfree(jvmtiEnv* jvmti, void* ptr) {
    if(ptr) {
        jvmti->Deallocate(static_cast<unsigned char*>(ptr));
    }
}

void drop(JNIEnv* env, std::initializer_list<jobject> refs) {
    for(jobject ref : refs) {
        if(ref) {
            env->DeleteLocalRef(ref);
        }
    }
}

void drop_global(JNIEnv* env, std::initializer_list<jobject> refs) {
    for(jobject ref : refs) {
        if(ref) {
            env->DeleteGlobalRef(ref);
        }
    }
}

std::vector<FieldInfo> fields_of(jvmtiEnv* jvmti, jclass cls, bool instance_only) {
    std::vector<FieldInfo> fields;
    jint count = 0;
    jfieldID* ids = nullptr;

    if(jvmti->GetClassFields(cls, &count, &ids) != JVMTI_ERROR_NONE) {
        return fields;
    }

    for(int i = 0; i < count; i++) {
        FieldInfo field{ids[i], "", "", 0};
        char* raw_name = nullptr;
        char* raw_sig = nullptr;
        jvmti->GetFieldModifiers(cls, ids[i], &field.mods);
        jvmti->GetFieldName(cls, ids[i], &raw_name, &raw_sig, nullptr);
        field.name = take(jvmti, raw_name);
        field.sig = take(jvmti, raw_sig);

        if(!instance_only || !(field.mods & kStatic)) {
            fields.push_back(field);
        }
    }

    jfree(jvmti, ids);

    return fields;
}

std::vector<MethodInfo> methods_of(jvmtiEnv* jvmti, jclass cls) {
    std::vector<MethodInfo> methods;
    jint count = 0;
    jmethodID* ids = nullptr;

    if(jvmti->GetClassMethods(cls, &count, &ids) != JVMTI_ERROR_NONE) {
        return methods;
    }

    for(int i = 0; i < count; i++) {
        MethodInfo method{ids[i], "", "", 0};
        char* raw_name = nullptr;
        char* raw_sig = nullptr;
        jvmti->GetMethodModifiers(ids[i], &method.mods);
        jvmti->GetMethodName(ids[i], &raw_name, &raw_sig, nullptr);
        method.name = take(jvmti, raw_name);
        method.sig = take(jvmti, raw_sig);
        methods.push_back(method);
    }

    jfree(jvmti, ids);

    return methods;
}

jfieldID field_id(JNIEnv* env, jclass cls, const char* name, const char* sig) {
    jfieldID id = cls && name && sig ? env->GetFieldID(cls, name, sig) : nullptr;

    return clear(env) ? nullptr : id;
}

std::vector<jfieldID> fields_of_type(JNIEnv* env, jclass cls, const std::string& sig) {
    std::vector<jfieldID> found;

    for(const FieldInfo& field : fields_of(jvmti(env), cls)) {
        if(field.sig == sig) {
            found.push_back(field.id);
        }
    }

    return found;
}

bool map_doubles(JNIEnv* env, jclass cls, jfieldID* out, int count) {
    std::string sig = "(" + std::string(count, 'D') + ")V";
    jmethodID ctor = method_id(env, cls, "<init>", sig.c_str());
    std::vector<jvalue> args(count);

    for(int i = 0; i < count; i++) {
        args[i].d = i + 1.0;
    }

    jobject probe = ctor ? env->NewObjectA(cls, ctor, args.data()) : nullptr;

    if(clear(env) || !probe) {
        return false;
    }

    for(const FieldInfo& field : fields_of(jvmti(env), cls)) {
        int slot = field.sig == "D" ? static_cast<int>(env->GetDoubleField(probe, field.id)) - 1 : -1;

        if(slot >= 0 && slot < count) {
            out[slot] = field.id;
        }
    }

    env->DeleteLocalRef(probe);

    return std::all_of(out, out + count, [](jfieldID id) {
        return id != nullptr;
    });
}

jfieldID field_of_type(JNIEnv* env, jclass cls, const std::string& sig) {
    std::vector<jfieldID> found = fields_of_type(env, cls, sig);

    return found.empty() ? nullptr : found[0];
}

jmethodID method_id(JNIEnv* env, jclass cls, const char* name, const char* sig) {
    jmethodID id = cls && name && sig ? env->GetMethodID(cls, name, sig) : nullptr;

    return clear(env) ? nullptr : id;
}

std::string to_string(JNIEnv* env, jobject text) {
    const char* chars = text ? env->GetStringUTFChars(static_cast<jstring>(text), nullptr) : nullptr;
    std::string ret = chars ? chars : "";

    if(chars) {
        env->ReleaseStringUTFChars(static_cast<jstring>(text), chars);
    }

    return ret;
}

std::string strip_sig(const char* sig) {
    std::string text = sig ? sig : "";

    if(text.size() > 2 && text.front() == 'L' && text.back() == ';') {
        return text.substr(1, text.size() - 2);
    }

    return text;
}

std::string class_name(jvmtiEnv* jvmti, jclass cls) {
    char* sig = nullptr;

    if(!jvmti || !cls || jvmti->GetClassSignature(cls, &sig, nullptr) != JVMTI_ERROR_NONE) {
        return "";
    }

    return strip_sig(take(jvmti, sig).c_str());
}

jclass base_class(JNIEnv* env, jobject object) {
    jvmtiEnv* jvmti_env = jvmti(env);
    jclass base = env->GetObjectClass(object);
    jclass parent = env->GetSuperclass(base);

    while(parent && class_name(jvmti_env, parent) != "java/lang/Object") {
        env->DeleteLocalRef(base);
        base = parent;
        parent = env->GetSuperclass(base);
    }

    drop(env, {parent});

    return base;
}

jobject class_loader(JNIEnv* env, jclass cls) {
    jclass class_class = env->FindClass("java/lang/Class");
    jmethodID get_loader = method_id(env, class_class, "getClassLoader", "()Ljava/lang/ClassLoader;");
    jobject loader = get_loader ? env->CallObjectMethod(cls, get_loader) : nullptr;
    env->DeleteLocalRef(class_class);

    return clear(env) ? nullptr : loader;
}

bool one_object_param(const std::string& sig) {
    return sig.rfind("(L", 0) == 0 && sig.find(';') + 1 == sig.find(')');
}

std::vector<std::string> class_chain(JNIEnv* env, jclass cls) {
    std::vector<std::string> chain;
    walk_hierarchy(env, cls, [&](jclass current) {
        chain.push_back(class_name(jvmti(env), current));

        return false;
    });

    return chain;
}

jclass load_class(JNIEnv* env, jclass owner, const std::string& name) {
    jclass class_class = env->FindClass("java/lang/Class");
    jmethodID for_name = env->GetStaticMethodID(class_class, "forName", "(Ljava/lang/String;ZLjava/lang/ClassLoader;)Ljava/lang/Class;");
    std::string dotted = name;
    std::replace(dotted.begin(), dotted.end(), '/', '.');
    jobject loader = class_loader(env, owner);
    jstring text = env->NewStringUTF(dotted.c_str());
    jobject found = env->CallStaticObjectMethod(class_class, for_name, text, JNI_FALSE, loader);
    drop(env, {text, loader, class_class});

    return clear(env) ? nullptr : static_cast<jclass>(found);
}
}
