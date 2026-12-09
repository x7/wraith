#include "../module.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/mc_mappings.h"

#include <algorithm>
#include <chrono>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Anti Debuff";
    module.category = "Visuals";
    module.description = "Removes Blindness and Nausea effects";
    module.settings.push_back(make_toggle("Blindness", true));
    Setting allow_sprint = make_toggle("Allow Sprint", false);
    allow_sprint.visible_if = "Blindness";
    module.settings.push_back(allow_sprint);
    module.settings.push_back(make_toggle("Nausea", true));
    module.update = update;

    return module;
}

RegisterModule registration(create);

enum class HideMode {
    Off,
    ZeroDuration,
    Remove
};

struct Debuff {
    int potion_id;
    const char* setting;
    jobject key = nullptr;
    jobject effect = nullptr;
    HideMode mode = HideMode::Off;
    jint duration = 0;
    std::chrono::steady_clock::time_point since;
};

constexpr int kBlindness = 15;
constexpr int kNausea = 9;

Debuff debuffs[] = {{kBlindness, "Blindness"}, {kNausea, "Nausea"}};

bool resolved = false;
jobject tracked_player = nullptr;
jfieldID potions_fid = nullptr;
jfieldID duration_fid = nullptr;
jmethodID map_get = nullptr;
jmethodID map_put = nullptr;
jmethodID map_remove = nullptr;

void resolve(JNIEnv* env, jobject player) {
    McNames& names = McNames::instance();
    jclass player_class = env->GetObjectClass(player);
    jclass map_class = env->FindClass("java/util/Map");
    jclass integer_class = env->FindClass("java/lang/Integer");
    potions_fid = jni_util::field_id(env, player_class, names.potion_map_field, names.potion_map_sig);
    map_get = jni_util::method_id(env, map_class, "get", "(Ljava/lang/Object;)Ljava/lang/Object;");
    map_put = jni_util::method_id(env, map_class, "put", "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
    map_remove = jni_util::method_id(env, map_class, "remove", "(Ljava/lang/Object;)Ljava/lang/Object;");
    jmethodID value_of = env->GetStaticMethodID(integer_class, "valueOf", "(I)Ljava/lang/Integer;");

    for(Debuff& debuff : debuffs) {
        jobject key = env->CallStaticObjectMethod(integer_class, value_of, debuff.potion_id);
        debuff.key = env->NewGlobalRef(key);
        env->DeleteLocalRef(key);
    }

    resolved = true;
    jni_util::drop(env, {player_class, map_class, integer_class});
}

const Names kDuration = {
    .mcp = "duration",
    .srg = "field_76460_b",
    .oneclient = "f_27731489",
    .cheatbreaker_1_7_10 = "IlIlIIIIIlIIlIlllIlIIIIlI",
    .cheatbreaker_1_8_9 = "IlIlllIlIlIllllIIlIIIllIl",
    .vanilla_1_7_10 = "b",
    .vanilla_1_8_9 = "c",
};

jfieldID find_duration(JNIEnv* env, jobject effect, int potion_id) {
    jclass effect_class = env->GetObjectClass(effect);
    std::vector<jni_util::FieldInfo> ints;

    for(const jni_util::FieldInfo& field : jni_util::fields_of(jni_util::jvmti(env), effect_class)) {
        if(field.sig == "I") {
            ints.push_back(field);
        }
    }

    env->DeleteLocalRef(effect_class);
    std::vector<const char*> names = name_candidates(kDuration);

    for(const jni_util::FieldInfo& field : ints) {
        if(std::find(names.begin(), names.end(), field.name) != names.end()) {
            return field.id;
        }
    }

    jfieldID longest = nullptr;
    jint longest_value = 0;
    bool has_id = false;

    for(const jni_util::FieldInfo& field : ints) {
        jint value = env->GetIntField(effect, field.id);
        bool is_id = !has_id && value == potion_id;
        has_id = has_id || is_id;

        if(!is_id && value > longest_value) {
            longest = field.id;
            longest_value = value;
        }
    }

    return has_id ? longest : nullptr;
}

void forget(JNIEnv* env, Debuff& debuff) {
    if(debuff.effect) {
        env->DeleteGlobalRef(debuff.effect);
    }

    debuff.effect = nullptr;
}

jint remaining_ticks(const Debuff& debuff) {
    auto elapsed = std::chrono::steady_clock::now() - debuff.since;
    long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();

    return debuff.duration - static_cast<jint>(ms / 50);
}

void restore(JNIEnv* env, jobject potions, Debuff& debuff) {
    if(!debuff.effect || !potions) {
        forget(env, debuff);

        return;
    }

    jint remaining = remaining_ticks(debuff);
    jobject current = env->CallObjectMethod(potions, map_get, debuff.key);
    bool was_removed = debuff.mode == HideMode::Remove && !current;
    bool still_zeroed = current && env->IsSameObject(current, debuff.effect) && env->GetIntField(current, duration_fid) == 0;

    if(remaining > 0 && (was_removed || still_zeroed)) {
        env->SetIntField(debuff.effect, duration_fid, remaining);
    }

    if(remaining > 0 && was_removed) {
        jobject previous = env->CallObjectMethod(potions, map_put, debuff.key, debuff.effect);
        jni_util::drop(env, {previous});
    }

    jni_util::drop(env, {current});
    jni_util::clear(env);
    forget(env, debuff);
}

void hide(JNIEnv* env, jobject potions, Debuff& debuff) {
    jobject effect = env->CallObjectMethod(potions, map_get, debuff.key);

    if(!effect) {
        return;
    }

    duration_fid = duration_fid ? duration_fid : find_duration(env, effect, debuff.potion_id);
    jint duration = duration_fid ? env->GetIntField(effect, duration_fid) : 0;

    if(duration <= 0) {
        env->DeleteLocalRef(effect);

        return;
    }

    forget(env, debuff);
    debuff.effect = env->NewGlobalRef(effect);
    debuff.duration = duration;
    debuff.since = std::chrono::steady_clock::now();
    env->SetIntField(effect, duration_fid, 0);

    if(debuff.mode == HideMode::Remove) {
        jobject removed = env->CallObjectMethod(potions, map_remove, debuff.key);
        jni_util::drop(env, {removed});
    }

    env->DeleteLocalRef(effect);
    jni_util::clear(env);
}

HideMode wanted_mode(Module& module, const Debuff& debuff) {
    if(!module.enabled || !module.setting(debuff.setting)->bool_val) {
        return HideMode::Off;
    }

    bool sprint = debuff.potion_id == kBlindness && module.setting("Allow Sprint")->bool_val;

    return sprint ? HideMode::Remove : HideMode::ZeroDuration;
}

void track_player(JNIEnv* env, jobject player) {
    if(env->IsSameObject(player, tracked_player)) {
        return;
    }

    for(Debuff& debuff : debuffs) {
        forget(env, debuff);
    }

    if(tracked_player) {
        env->DeleteWeakGlobalRef(tracked_player);
    }

    tracked_player = player ? env->NewWeakGlobalRef(player) : nullptr;
}

void update(JNIEnv* env, Module& module, bool) {
    jobject player = Game::instance().local_player(env);
    track_player(env, player);

    if(!player) {
        return;
    }

    if(!resolved) {
        resolve(env, player);
    }

    jobject potions = potions_fid ? env->GetObjectField(player, potions_fid) : nullptr;

    for(Debuff& debuff : debuffs) {
        HideMode mode = potions ? wanted_mode(module, debuff) : HideMode::Off;

        if(mode != debuff.mode) {
            restore(env, potions, debuff);
        }

        debuff.mode = mode;

        if(mode != HideMode::Off) {
            hide(env, potions, debuff);
        }
    }

    jni_util::drop(env, {potions, player});
}
}
}
