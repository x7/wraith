#pragma once

#include <jni.h>

namespace wraith::attack {
constexpr unsigned kHitSelect = 1u << 0;
constexpr unsigned kSprintReset = 1u << 1;

using Filter = bool (*)(JNIEnv* env, jobject target);
using Listener = void (*)(JNIEnv* env, jobject target);

bool ready(JNIEnv* env, jobject player);
void use(JNIEnv* env, unsigned owner, bool on);
void set_filter(Filter filter);
void listen(Listener listener);
}
