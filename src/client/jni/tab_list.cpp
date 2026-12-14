#include "tab_list.h"

#include "../core/log.h"
#include "game.h"
#include "jni_util.h"

#include <algorithm>
#include <vector>

namespace wraith::tab_list {
namespace {
enum class State {
    Unknown,
    Ready,
    Unavailable
};

const std::string kMapSig = "Ljava/util/Map;";
const std::string kProfileSig = "Lcom/mojang/authlib/GameProfile;";

State state = State::Unknown;
jfieldID handler_fid = nullptr;
std::vector<jfieldID> map_fids;
jmethodID keys_mid = nullptr;
jmethodID values_mid = nullptr;
jmethodID to_array_mid = nullptr;
jmethodID profile_name_mid = nullptr;
jclass string_class = nullptr;
jclass value_class = nullptr;
jfieldID profile_fid = nullptr;
jfieldID ping_fid = nullptr;

bool handler_type(JNIEnv* env, jclass owner, const jni_util::FieldInfo& field, const std::string& mc_sig) {
    if(field.sig.size() < 3 || field.sig[0] != 'L' || field.sig.rfind("Ljava/", 0) == 0) {
        return false;
    }

    jclass type = jni_util::load_class(env, owner, field.sig.substr(1, field.sig.size() - 2));
    bool found = type && jni_util::field_of_type(env, type, mc_sig);
    std::vector<jfieldID> maps = found ? jni_util::fields_of_type(env, type, kMapSig) : std::vector<jfieldID>{};
    jni_util::drop(env, {type});

    if(maps.empty()) {
        return false;
    }

    handler_fid = field.id;
    map_fids = maps;

    return true;
}

bool find_handler(JNIEnv* env, jobject self) {
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    jclass mc_cls = env->GetObjectClass(Game::instance().minecraft());
    std::string mc_sig = "L" + jni_util::class_name(jvmti, mc_cls) + ";";
    jclass self_cls = env->GetObjectClass(self);
    jni_util::drop(env, {mc_cls});

    jni_util::walk_hierarchy(env, self_cls, [&](jclass cls) {
        for(const jni_util::FieldInfo& field : jni_util::fields_of(jvmti, cls)) {
            if(handler_type(env, cls, field, mc_sig)) {
                return true;
            }
        }

        return false;
    });

    jni_util::drop(env, {self_cls});

    return handler_fid != nullptr;
}

bool learn_java(JNIEnv* env) {
    jclass map = env->FindClass("java/util/Map");
    jclass collection = env->FindClass("java/util/Collection");
    jclass text = env->FindClass("java/lang/String");
    keys_mid = jni_util::method_id(env, map, "keySet", "()Ljava/util/Set;");
    values_mid = jni_util::method_id(env, map, "values", "()Ljava/util/Collection;");
    to_array_mid = jni_util::method_id(env, collection, "toArray", "()[Ljava/lang/Object;");
    string_class = text ? static_cast<jclass>(env->NewGlobalRef(text)) : nullptr;
    jni_util::drop(env, {map, collection, text});

    return keys_mid && values_mid && to_array_mid && string_class;
}

bool resolve(JNIEnv* env, jobject self) {
    if(state != State::Unknown) {
        return state == State::Ready;
    }

    bool ok = learn_java(env) && find_handler(env, self);
    state = ok ? State::Ready : State::Unavailable;
    wraith_log << "[Wraith] Tab list: handler=" << (handler_fid != nullptr) << " maps=" << map_fids.size() << std::endl;

    return ok;
}

void learn_value(JNIEnv* env, jobject value) {
    jclass cls = env->GetObjectClass(value);

    if(!value_class || !env->IsSameObject(cls, value_class)) {
        jni_util::drop_global(env, {value_class});
        value_class = static_cast<jclass>(env->NewGlobalRef(cls));
        profile_fid = jni_util::field_of_type(env, cls, kProfileSig);
        ping_fid = jni_util::field_of_type(env, cls, "I");
    }

    jni_util::drop(env, {cls});
}

std::string profile_name(JNIEnv* env, jobject value) {
    jobject profile = profile_fid ? env->GetObjectField(value, profile_fid) : nullptr;
    jclass profile_cls = profile && !profile_name_mid ? env->GetObjectClass(profile) : nullptr;

    if(profile_cls) {
        profile_name_mid = jni_util::method_id(env, profile_cls, "getName", "()Ljava/lang/String;");
    }

    jobject text = profile && profile_name_mid ? env->CallObjectMethod(profile, profile_name_mid) : nullptr;
    std::string ret = jni_util::clear(env) ? "" : jni_util::to_string(env, text);
    jni_util::drop(env, {profile, profile_cls, text});

    return ret;
}

jobjectArray as_array(JNIEnv* env, jobject map, jmethodID view) {
    jobject items = env->CallObjectMethod(map, view);
    jobject array = items && !jni_util::clear(env) ? env->CallObjectMethod(items, to_array_mid) : nullptr;
    jni_util::clear(env);
    jni_util::drop(env, {items});

    return static_cast<jobjectArray>(array);
}

void add_entry(JNIEnv* env, jobject key, jobject value, Entries& out) {
    bool text = key && env->IsInstanceOf(key, string_class);

    if(value) {
        learn_value(env, value);
    }

    std::string name = text ? jni_util::to_string(env, key) : "";
    name = name.empty() && value ? profile_name(env, value) : name;
    int ms = value && ping_fid ? env->GetIntField(value, ping_fid) : -1;

    if(!name.empty()) {
        out[strip_codes(name)] = ms;
    }
}

void collect(JNIEnv* env, jobject map, Entries& out) {
    jobjectArray keys = as_array(env, map, keys_mid);
    jobjectArray values = as_array(env, map, values_mid);
    jsize len = keys && values ? std::min(env->GetArrayLength(keys), env->GetArrayLength(values)) : 0;

    for(jsize idx = 0; idx < len; idx++) {
        jobject key = env->GetObjectArrayElement(keys, idx);
        jobject value = env->GetObjectArrayElement(values, idx);
        add_entry(env, key, value, out);
        jni_util::drop(env, {key, value});
    }

    jni_util::drop(env, {keys, values});
}
}

std::string strip_codes(const std::string& text) {
    std::string ret;

    for(size_t pos = 0; pos < text.size(); pos++) {
        bool code = pos + 2 < text.size() && static_cast<unsigned char>(text[pos]) == 0xC2 && static_cast<unsigned char>(text[pos + 1]) == 0xA7;

        if(code) {
            pos += 2;
            continue;
        }

        ret += text[pos];
    }

    return ret;
}

bool entries(JNIEnv* env, Entries& out) {
    jobject self = Game::instance().local_player(env);
    jobject handler = self && resolve(env, self) ? env->GetObjectField(self, handler_fid) : nullptr;

    for(size_t idx = 0; handler && idx < map_fids.size(); idx++) {
        jobject map = env->GetObjectField(handler, map_fids[idx]);

        if(map) {
            collect(env, map, out);
        }

        jni_util::drop(env, {map});
    }

    bool ok = handler != nullptr;
    jni_util::drop(env, {handler, self});

    return ok;
}
}
