#pragma once

#include <jni.h>

namespace wraith::packet_hold {
enum Way {
    Outbound,
    Inbound,
    WayCount
};

constexpr unsigned kBlink = 1;
constexpr unsigned kLag = 2;
constexpr unsigned kLagRange = 4;

using Watcher = bool (*)(JNIEnv* env, jobject manager, jobject packet);

bool ready(JNIEnv* env);
void watch_out(Watcher fn);
void dispatch(JNIEnv* env, jobject manager, jobject packet);
void claim(JNIEnv* env, unsigned owner, int way, bool on, bool replay);
void release_aged(JNIEnv* env, unsigned owner, int way, long min_age_ms);
void set_ping_fix(bool on);
}
