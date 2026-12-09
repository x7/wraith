#pragma once

#include <jni.h>

namespace wraith::mouse_over_patch {
constexpr double kVanillaReach = 3.0;

bool apply(JNIEnv* env);
void set_reach(JNIEnv* env, double reach);
void set_expand(JNIEnv* env, float expand);
}
