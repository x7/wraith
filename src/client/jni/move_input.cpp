#include "move_input.h"
#include "jni_util.h"
#include "mc_mappings.h"
#include "../core/log.h"

namespace wraith::move_input {
namespace {
jfieldID input_fid = nullptr;
jfieldID forward_fid = nullptr;
jfieldID strafe_fid = nullptr;
jfieldID jump_fid = nullptr;
jfieldID sneak_fid = nullptr;
bool learned = false;
jobject owner = nullptr;
jobject original = nullptr;
jobject stand_in = nullptr;

jclass base_class(JNIEnv* env, jobject obj) {
    jclass cls = env->GetObjectClass(obj);
    jclass parent = env->GetSuperclass(cls);
    jclass grand = parent ? env->GetSuperclass(parent) : nullptr;

    while(grand) {
        env->DeleteLocalRef(cls);
        cls = parent;
        parent = grand;
        grand = env->GetSuperclass(parent);
    }

    jni_util::drop(env, {parent});

    return cls;
}

void learn(JNIEnv* env, jclass base) {
    McNames& names = McNames::instance();
    std::vector<jfieldID> flags = jni_util::fields_of_type(env, base, "Z");
    learned = true;
    forward_fid = jni_util::field_id(env, base, names.input_forward_field, "F");
    strafe_fid = jni_util::field_id(env, base, names.input_strafe_field, "F");
    jump_fid = flags.size() == 2 ? flags[0] : nullptr;
    sneak_fid = flags.size() == 2 ? flags[1] : nullptr;
    wraith_log << "[Wraith] Move input: forward=" << (forward_fid != nullptr) << " strafe=" << (strafe_fid != nullptr) << " flags=" << flags.size() << std::endl;
}

bool swappable(JNIEnv* env, jobject input) {
    jclass cls = env->GetObjectClass(input);
    jclass base = base_class(env, input);
    bool reads_keys = !env->IsSameObject(cls, base);

    if(!learned) {
        learn(env, base);
    }

    jni_util::drop(env, {base, cls});

    return reads_keys && forward_fid && strafe_fid && jump_fid && sneak_fid;
}

void write(JNIEnv* env, jobject input, const Keys& keys) {
    env->SetFloatField(input, forward_fid, keys.forward);
    env->SetFloatField(input, strafe_fid, keys.strafe);
    env->SetBooleanField(input, jump_fid, keys.jump);
    env->SetBooleanField(input, sneak_fid, keys.sneak);
}

Keys read(JNIEnv* env, jobject input) {
    Keys keys;
    keys.forward = env->GetFloatField(input, forward_fid);
    keys.strafe = env->GetFloatField(input, strafe_fid);
    keys.jump = env->GetBooleanField(input, jump_fid);
    keys.sneak = env->GetBooleanField(input, sneak_fid);

    return keys;
}

void swap_in(JNIEnv* env, jobject player, const Keys& keys) {
    jobject input = field(env, player) ? env->GetObjectField(player, input_fid) : nullptr;
    jobject fresh = input && swappable(env, input) ? blank(env, input) : nullptr;

    if(fresh) {
        write(env, fresh, keys);
        owner = env->NewGlobalRef(player);
        original = env->NewGlobalRef(input);
        stand_in = env->NewGlobalRef(fresh);
        env->SetObjectField(player, input_fid, fresh);
    }

    jni_util::drop(env, {fresh, input});
}
}

jfieldID field(JNIEnv* env, jobject player) {
    if(input_fid) {
        return input_fid;
    }

    McNames& names = McNames::instance();
    jclass cls = names.movement_input_field ? env->GetObjectClass(player) : nullptr;
    input_fid = cls ? jni_util::field_id(env, cls, names.movement_input_field, names.movement_input_sig) : nullptr;
    jni_util::drop(env, {cls});

    return input_fid;
}

jobject blank(JNIEnv* env, jobject input) {
    jclass base = base_class(env, input);
    jobject idle = env->AllocObject(base);
    env->DeleteLocalRef(base);

    return jni_util::clear(env) ? nullptr : idle;
}

void hold(JNIEnv* env, jobject player, const Keys& keys) {
    if(stand_in && !env->IsSameObject(owner, player)) {
        release(env);
    }

    if(stand_in) {
        write(env, stand_in, keys);
        return;
    }

    swap_in(env, player, keys);
}

void release(JNIEnv* env) {
    if(!stand_in) {
        return;
    }

    jobject input = env->GetObjectField(owner, input_fid);
    write(env, original, read(env, stand_in));

    if(env->IsSameObject(input, stand_in)) {
        env->SetObjectField(owner, input_fid, original);
    }

    jni_util::drop(env, {input});
    jni_util::drop_global(env, {owner, original, stand_in});
    owner = nullptr;
    original = nullptr;
    stand_in = nullptr;
}
}
