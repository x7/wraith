#include "own_sprint.h"
#include "class_patch.h"
#include "game.h"
#include "jni_util.h"
#include "player.h"
#include "../core/log.h"

#include <algorithm>
#include <string>
#include <vector>

namespace wraith::own_sprint {
namespace {
enum class State {
    Unknown,
    Ready,
    Unavailable
};

struct Entry {
    jfieldID type = nullptr;
    jfieldID id = nullptr;
    jfieldID value = nullptr;
    jmethodID create = nullptr;
    bool learned = false;
};

const char* const kUpdateSig = "(Ljava/util/List;)V";
const char* const kKeepSig = "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;";
const char* const kLockSig = "Ljava/util/concurrent/locks/ReadWriteLock;";
constexpr jint kSprintBit = 0x08;

State state = State::Unknown;
jvmtiEnv* patcher = nullptr;
jclass watcher = nullptr;
jclass helper = nullptr;
jfieldID watcher_fid = nullptr;
Entry entry;
jclass byte_class = nullptr;
jclass list_class = nullptr;
jmethodID byte_value = nullptr;
jmethodID byte_of = nullptr;
jmethodID list_copy = nullptr;
jmethodID list_items = nullptr;
jmethodID list_set = nullptr;
std::string helper_name;
std::string update_name;
bool gate = false;
bool keeping = false;

bool learn_entry(JNIEnv* env, jobject item) {
    if(entry.learned) {
        return entry.create != nullptr;
    }

    entry.learned = true;
    jclass cls = env->GetObjectClass(item);
    std::vector<jfieldID> numbers = jni_util::fields_of_type(env, cls, "I");
    entry.value = jni_util::field_of_type(env, cls, "Ljava/lang/Object;");

    if(numbers.size() == 2 && entry.value) {
        entry.type = numbers[0];
        entry.id = numbers[1];
        entry.create = jni_util::method_id(env, cls, "<init>", "(IILjava/lang/Object;)V");
    }

    jni_util::drop(env, {cls});
    wraith_log << "[Wraith] Own sprint: entry=" << (entry.create != nullptr) << std::endl;

    return entry.create != nullptr;
}

jobject flags_of(JNIEnv* env, jobject item) {
    if(!item || !learn_entry(env, item) || env->GetIntField(item, entry.type) != 0 || env->GetIntField(item, entry.id) != 0) {
        return nullptr;
    }

    jobject value = env->GetObjectField(item, entry.value);

    if(value && env->IsInstanceOf(value, byte_class)) {
        return value;
    }

    jni_util::drop(env, {value});

    return nullptr;
}

jobject with_flags(JNIEnv* env, jobject list, jobject item, jsize idx, jint flags) {
    jclass cls = env->GetObjectClass(item);
    jobject value = env->CallStaticObjectMethod(byte_class, byte_of, static_cast<jbyte>(flags));
    jobject changed = env->NewObject(cls, entry.create, 0, 0, value);
    jobject copy = env->NewObject(list_class, list_copy, list);
    jobject old = changed && copy ? env->CallObjectMethod(copy, list_set, idx, changed) : nullptr;
    jni_util::drop(env, {old, changed, value, cls});

    return jni_util::clear(env) ? nullptr : copy;
}

jobject keep_in(JNIEnv* env, jobject self, jobject list, jobject item, jsize idx) {
    jobject value = flags_of(env, item);

    if(!value) {
        return nullptr;
    }

    jint flags = env->CallByteMethod(value, byte_value);
    bool sprinting = player::sprinting(env, self);
    jni_util::drop(env, {value});

    if(((flags & kSprintBit) != 0) == sprinting) {
        return nullptr;
    }

    wraith_log << "[Wraith] Own sprint: ignored late sprint=" << !sprinting << std::endl;

    return with_flags(env, list, item, idx, flags ^ kSprintBit);
}

jobject kept_list(JNIEnv* env, jobject self, jobject list) {
    jobjectArray items = static_cast<jobjectArray>(env->CallObjectMethod(list, list_items));
    jobject ret = nullptr;

    for(jsize idx = 0; items && idx < env->GetArrayLength(items) && !ret; idx++) {
        jobject item = env->GetObjectArrayElement(items, idx);
        ret = keep_in(env, self, list, item, idx);
        jni_util::drop(env, {item});
    }

    jni_util::drop(env, {items});

    return jni_util::clear(env) ? nullptr : ret;
}

jobject JNICALL native_keep(JNIEnv* env, jclass, jobject updated, jobject list) {
    jobject self = keeping && list ? Game::instance().local_player(env) : nullptr;
    jobject mine = self ? env->GetObjectField(self, watcher_fid) : nullptr;
    jobject kept = mine && env->IsSameObject(mine, updated) ? kept_list(env, self, list) : nullptr;
    jni_util::drop(env, {mine, self});

    return kept ? kept : list;
}

bool learn_java(JNIEnv* env) {
    jclass bytes = env->FindClass("java/lang/Byte");
    jclass lists = env->FindClass("java/util/ArrayList");
    jclass any_list = env->FindClass("java/util/List");

    if(bytes && lists && any_list) {
        byte_class = static_cast<jclass>(env->NewGlobalRef(bytes));
        list_class = static_cast<jclass>(env->NewGlobalRef(lists));
        byte_value = env->GetMethodID(bytes, "byteValue", "()B");
        byte_of = env->GetStaticMethodID(bytes, "valueOf", "(B)Ljava/lang/Byte;");
        list_copy = env->GetMethodID(lists, "<init>", "(Ljava/util/Collection;)V");
        list_set = env->GetMethodID(lists, "set", "(ILjava/lang/Object;)Ljava/lang/Object;");
        list_items = env->GetMethodID(any_list, "toArray", "()[Ljava/lang/Object;");
    }

    jni_util::drop(env, {any_list, lists, bytes});

    return !jni_util::clear(env) && list_items;
}

bool learn_watcher(JNIEnv* env, jclass type) {
    std::vector<jni_util::FieldInfo> fields = jni_util::fields_of(patcher, type);
    bool locked = std::any_of(fields.begin(), fields.end(), [](const jni_util::FieldInfo& field) {
        return field.sig == kLockSig;
    });

    if(!locked) {
        return false;
    }

    int found = 0;

    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, type)) {
        bool updates = method.sig == kUpdateSig && !(method.mods & jni_util::kNoBody);
        update_name = updates ? method.name : update_name;
        found += updates;
    }

    watcher = found == 1 ? static_cast<jclass>(env->NewGlobalRef(type)) : nullptr;

    return watcher != nullptr;
}

bool find_watcher(JNIEnv* env, jobject self) {
    jclass base = jni_util::base_class(env, self);

    for(const jni_util::FieldInfo& field : jni_util::fields_of(patcher, base)) {
        bool foreign = field.sig.rfind("L", 0) == 0 && field.sig.rfind("Ljava/", 0) != 0;
        jclass type = foreign && !watcher ? jni_util::load_class(env, base, jni_util::strip_sig(field.sig.c_str())) : nullptr;

        if(type && learn_watcher(env, type)) {
            watcher_fid = field.id;
        }

        jni_util::drop(env, {type});
    }

    jni_util::drop(env, {base});

    return watcher != nullptr;
}

std::vector<unsigned char> patch_update(const unsigned char* data, size_t length) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, update_name, kUpdateSig, info);

    if(!code_pos) {
        return {};
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t keep_ref = pool.method_ref(pool.class_ref(helper_name), "keep", kKeepSig);
    uint16_t list_ref = pool.class_ref("java/util/List");
    std::vector<uint8_t> prefix = {
        0x2A, 0x2B,
        0xB8, static_cast<uint8_t>(keep_ref >> 8), static_cast<uint8_t>(keep_ref),
        0xC0, static_cast<uint8_t>(list_ref >> 8), static_cast<uint8_t>(list_ref),
        0x4C,
    };

    return class_patch::insert_prefix(data, length, info, code_pos, pool, gate ? class_patch::gated(pool, helper_name, prefix) : prefix, 2);
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(redefined && helper && env->IsSameObject(redefined, watcher)) {
        class_patch::hand_back(jvmti, patch_update(data, static_cast<size_t>(length)), new_length, new_data);
    }
}
}

bool ready(JNIEnv* env, jobject self) {
    if(state != State::Unknown) {
        return state == State::Ready;
    }

    state = State::Unavailable;
    patcher = class_patch::create(env, on_class_file);

    if(!patcher || !learn_java(env) || !find_watcher(env, self)) {
        wraith_log << "[Wraith] Own sprint: data watcher not found" << std::endl;

        return false;
    }

    helper_name = jni_util::class_name(patcher, watcher) + "$OwnSprint";
    helper = class_patch::native_helper(env, watcher, helper_name, {
        {"keep", kKeepSig, reinterpret_cast<void*>(native_keep)},
    });
    gate = class_patch::has_gate(env, helper);
    bool ok = helper && class_patch::retransform(env, patcher, watcher);
    state = ok ? State::Ready : State::Unavailable;
    wraith_log << "[Wraith] Own sprint: patched " << helper_name << "." << update_name << " ok=" << ok << std::endl;

    return ok;
}

void keep(JNIEnv* env, bool on) {
    if(state != State::Ready || keeping == on) {
        return;
    }

    keeping = on;
    class_patch::set_gate(env, helper, on);
}
}
