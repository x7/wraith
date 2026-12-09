#include "../module.h"
#include "../../input/input.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <string>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Auto Weapon";
    module.category = "Combat";
    module.description = "Switches to your best sword when attacking";
    Setting delay = make_slider("Delay", 100.0f, 0.0f, 500.0f, 10.0f);
    delay.suffix = "ms";
    module.settings.push_back(delay);
    module.settings.push_back(make_toggle("Attack Only", true));
    module.update = update;

    return module;
}

RegisterModule registration(create);

using Clock = std::chrono::steady_clock;

constexpr int kRecentHitMs = 350;

bool waiting = false;
Clock::time_point wait_start;
Clock::time_point last_hit;

bool string_mentions(JNIEnv* env, jobject text, const std::string& word) {
    const char* chars = text ? env->GetStringUTFChars(static_cast<jstring>(text), nullptr) : nullptr;

    if(!chars) {
        return false;
    }

    std::string lower = chars;
    env->ReleaseStringUTFChars(static_cast<jstring>(text), chars);
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });

    return lower.find(word) != std::string::npos;
}

bool class_mentions(JNIEnv* env, jobject item, jclass cls, const std::string& word) {
    for(const jni_util::FieldInfo& field : jni_util::fields_of(jni_util::jvmti(env), cls)) {
        jobject text = field.sig == "Ljava/lang/String;" ? env->GetObjectField(item, field.id) : nullptr;
        bool found = string_mentions(env, text, word);
        jni_util::drop(env, {text});

        if(found) {
            return true;
        }
    }

    return false;
}

bool is_sword(JNIEnv* env, jobject item) {
    jclass cls = env->GetObjectClass(item);
    bool sword = false;
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        sword = class_mentions(env, item, current, "sword");

        return sword;
    });
    env->DeleteLocalRef(cls);

    return sword;
}

float sword_damage(JNIEnv* env, jobject item) {
    jclass cls = env->GetObjectClass(item);
    float damage = 0.0f;

    for(const jni_util::FieldInfo& field : jni_util::fields_of(jni_util::jvmti(env), cls)) {
        if(field.sig == "F") {
            damage = env->GetFloatField(item, field.id);
            break;
        }
    }

    env->DeleteLocalRef(cls);

    return damage;
}

float weapon_score(JNIEnv* env, jobject player, int slot) {
    jobject stack = player::hotbar_stack(env, player, slot);
    jobject item = player::item_of(env, stack);
    float score = item && is_sword(env, item) ? 1.0f + sword_damage(env, item) : 0.0f;
    jni_util::drop(env, {item, stack});
    jni_util::clear(env);

    return score;
}

int better_weapon(JNIEnv* env, jobject player) {
    int held = player::held_slot(env, player);
    float best = weapon_score(env, player, held);
    int slot = -1;

    for(int i = 0; i < player::kHotbarSize; i++) {
        float score = i == held ? 0.0f : weapon_score(env, player, i);

        if(score > best) {
            best = score;
            slot = i;
        }
    }

    return slot;
}

bool delay_elapsed(float delay_ms) {
    Clock::time_point now = Clock::now();

    if(!waiting) {
        waiting = true;
        wait_start = now;
    }

    return std::chrono::duration_cast<std::chrono::milliseconds>(now - wait_start).count() >= static_cast<long>(delay_ms);
}

bool wants_weapon(JNIEnv* env, Module& module) {
    Game& game = Game::instance();
    Input& input = Input::instance();
    jobject attack = input.keybind("key.attack");
    bool attacking = attack && input.keybind_held(env, attack);
    jobject mouse_over = game.mouse_over(env);
    bool aiming = mouse_over && game.hit_of(env, mouse_over) == Hit::Entity;
    jni_util::drop(env, {mouse_over});
    Clock::time_point now = Clock::now();

    if(aiming && attacking) {
        last_hit = now;
    }

    bool recent = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_hit).count() < kRecentHitMs;
    bool attack_only = module.setting("Attack Only")->bool_val;

    return (aiming || recent) && (!attack_only || attacking || recent);
}

void update(JNIEnv* env, Module& module, bool playing) {
    jobject player = module.enabled && playing ? Game::instance().local_player(env) : nullptr;
    int slot = player && wants_weapon(env, module) ? better_weapon(env, player) : -1;

    if(slot < 0) {
        waiting = false;
        jni_util::drop(env, {player});

        return;
    }

    if(delay_elapsed(module.setting("Delay")->float_val)) {
        player::select_slot(env, player, slot);
        waiting = false;
    }

    jni_util::drop(env, {player});
}
}
}
