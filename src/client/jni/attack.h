#pragma once

#include <jni.h>

namespace wraith::attack {
constexpr unsigned kHitSelect = 1u << 0;
constexpr unsigned kSprintReset = 1u << 1;
constexpr unsigned kDisplacement = 1u << 2;

using Filter = bool (*)(JNIEnv* env, jobject target);
using Listener = void (*)(JNIEnv* env, jobject target);

bool ready(JNIEnv* env, jobject player);
void use(JNIEnv* env, unsigned owner, bool on);
void set_filter(Filter filter);
void set_takeover(Filter takeover);
void perform(JNIEnv* env, jobject target);
bool replays();
void listen(Listener listener);
}
