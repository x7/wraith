#include "jni_util.h"
#include "mc_mappings.h"
#include "../core/log.h"

#include <algorithm>
#include <cstring>

#include "obf_srg_names.inc"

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
    }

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

std::vector<const char*> candidate_names(const char* const* names) {
    static const obf_tables::Build* build = nullptr;
    const char* minecraft = McNames::instance().minecraft_class;

    for(const auto& candidate : obf_tables::kBuilds) {
        if(!build && minecraft && std::strcmp(candidate.minecraft, minecraft) == 0) {
            build = &candidate;
            wraith_log << "[Wraith] Name tables: " << candidate.version << std::endl;
        }
    }

    const obf_tables::Member* first = build ? build->members : nullptr;
    const obf_tables::Member* last = build ? build->members + build->member_count : nullptr;
    std::vector<const char*> candidates;

    for(int i = 0; names[i]; i++) {
        auto member = std::find_if(first, last, [&](const obf_tables::Member& entry) {
            return std::strcmp(entry.srg, names[i]) == 0;
        });

        if(member != last) {
            candidates.push_back(member->name);
        }
    }

    for(int i = 0; names[i]; i++) {
        candidates.push_back(names[i]);
    }

    candidates.push_back(nullptr);

    return candidates;
}

jfieldID field_id(JNIEnv* env, jclass cls, const char* name, const char* sig) {
    jfieldID id = cls && name && sig ? env->GetFieldID(cls, name, sig) : nullptr;

    return clear(env) ? nullptr : id;
}

jmethodID method_id(JNIEnv* env, jclass cls, const char* name, const char* sig) {
    jmethodID id = cls && name && sig ? env->GetMethodID(cls, name, sig) : nullptr;

    return clear(env) ? nullptr : id;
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
}
