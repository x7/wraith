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

bool ready(JNIEnv* env);
void claim(JNIEnv* env, unsigned owner, int way, bool on, bool replay);
void release_aged(JNIEnv* env, unsigned owner, int way, long min_age_ms);
void set_ping_fix(bool on);
}
