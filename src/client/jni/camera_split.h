#pragma once

#include <jni.h>

namespace wraith::camera_split {
constexpr unsigned kFreelook = 1;
constexpr unsigned kSilent = 2;

bool ready(JNIEnv* env, jobject player);
void hold(JNIEnv* env, jobject player, unsigned owner, bool on);
bool held(unsigned owner);
bool tracking(JNIEnv* env, jobject player);
float yaw();
float pitch();
}
