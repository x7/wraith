#include "knockback_delay.h"

#include "../module.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/packet_hold.h"
#include "../../jni/player.h"
#include "enemies.h"
#include "weapons.h"

#include <atomic>
#include <chrono>
#include <utility>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Setting delay_range(const char* name) {
    Setting delay = make_range(name, 100.0f, 150.0f, 0.0f, 1000.0f, 10.0f);
    delay.suffix = "ms";

    return delay;
}

Module create() {
    Module module;
    module.name = "Knockback Delay";
    module.category = "Combat";
    module.description = "Makes the knockback you take land a moment later";
    module.settings.push_back(delay_range("Ground Delay"));
    module.settings.push_back(delay_range("Air Delay"));
    Setting distance = make_slider("Distance to Target", 6.0f, 1.0f, 10.0f, 0.1f);
    distance.suffix = "m";
    module.settings.push_back(distance);
    module.settings.push_back(make_toggle("Holding Weapon", true));
    module.settings.push_back(make_toggle("Looking at Player", false));
    Setting cooldown = make_slider("Cooldown", 500.0f, 0.0f, 2000.0f, 50.0f);
    cooldown.suffix = "ms";
    module.settings.push_back(cooldown);
    Setting chance = make_slider("Chance", 100.0f, 0.0f, 100.0f);
    chance.suffix = "%";
    module.settings.push_back(chance);
    module.update = update;

    return module;
}

RegisterModule registration(create);

using Clock = std::chrono::steady_clock;

std::atomic<int> own_id{0};
std::atomic<int> next_delay{0};
std::atomic<bool> held{false};
std::atomic<bool> teleported{false};
bool landed = false;
Clock::time_point hit_at;
Clock::time_point release_at;
Clock::time_point ready_at;

void on_knockback(JNIEnv* env, int entity_id) {
    int delay = next_delay;

    if(held || delay <= 0 || entity_id != own_id) {
        return;
    }

    teleported = false;
    hit_at = Clock::now();
    release_at = hit_at + std::chrono::milliseconds(delay);
    packet_hold::claim(env, packet_hold::kKnockbackDelay, packet_hold::Inbound, true, true);
    held = true;
}

void on_teleport() {
    teleported = true;
}

bool looking_at_player(JNIEnv* env) {
    Hit hit = Hit::Miss;
    jobject target = Game::instance().looked_at(env, hit);
    bool found = target && player::kind_of(env, target) == player::Kind::Player;
    jni_util::drop(env, {target});

    return found;
}

int pick_delay(JNIEnv* env, Module& module, jobject self, double distance) {
    if(Clock::now() < ready_at || random_between(0.0f, 100.0f) >= module.setting("Chance")->float_val) {
        return 0;
    }

    if(module.setting("Holding Weapon")->bool_val && !weapons::holding(env, self)) {
        return 0;
    }

    if(module.setting("Looking at Player")->bool_val && !looking_at_player(env)) {
        return 0;
    }

    if(distance < 0.0 || distance > module.setting("Distance to Target")->float_val) {
        return 0;
    }

    const char* range = player::on_ground(env, self) ? "Ground Delay" : "Air Delay";

    return static_cast<int>(random_in_range(*module.setting(range)));
}

void update(JNIEnv* env, Module& module, bool playing) {
    bool in_world = Game::instance().in_world(env);
    jobject self = module.enabled && playing && packet_hold::ready(env) ? Game::instance().local_player(env) : nullptr;
    enemies::Nearby nearby = self ? enemies::nearby(env, self) : enemies::Nearby();

    if(self) {
        own_id = player::entity_id(env, self);
    }

    packet_hold::keep_live(std::move(nearby.players));
    packet_hold::watch_knockback(env, self ? on_knockback : nullptr, on_teleport);
    landed = held && self && !teleported && Clock::now() >= release_at;

    if(held && (landed || teleported || !self)) {
        packet_hold::claim(env, packet_hold::kKnockbackDelay, packet_hold::Inbound, false, in_world);
        landed = landed && packet_hold::released_since(packet_hold::Inbound, hit_at);
        ready_at = Clock::now() + std::chrono::milliseconds(static_cast<int>(module.setting("Cooldown")->float_val));
        next_delay = 0;
        held = false;
    }

    next_delay = self ? pick_delay(env, module, self, nearby.distance) : 0;

    jni_util::drop(env, {self});
}
}

bool knockback_delay::holding() {
    return held;
}

bool knockback_delay::just_landed() {
    return landed;
}
}
