#pragma once

#include <jni.h>

#include <chrono>
#include <set>

namespace wraith::packet_hold {
enum Way {
    Outbound,
    Inbound,
    WayCount
};

constexpr unsigned kBlink = 1;
constexpr unsigned kLag = 2;
constexpr unsigned kLagRange = 4;
constexpr unsigned kKnockbackDelay = 8;

using Clock = std::chrono::steady_clock;
using Watcher = bool (*)(JNIEnv* env, jobject manager, jobject packet);
using KnockbackWatcher = void (*)(JNIEnv* env, int entity_id);
using TeleportWatcher = void (*)();

bool ready(JNIEnv* env);
void watch_out(Watcher fn);
void watch_knockback(JNIEnv* env, KnockbackWatcher on_knockback, TeleportWatcher on_teleport);
void keep_live(std::set<int> players);
void dispatch(JNIEnv* env, jobject manager, jobject packet);
void claim(JNIEnv* env, unsigned owner, int way, bool on, bool replay);
void release_aged(JNIEnv* env, unsigned owner, int way, long min_age_ms);
bool released_since(int way, Clock::time_point at);
void set_ping_fix(bool on);
}
