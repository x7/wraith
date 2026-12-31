#pragma once

#include <jni.h>

namespace wraith::move_input {
struct Keys {
    float forward = 0.0f;
    float strafe = 0.0f;
    bool jump = false;
    bool sneak = false;
};

jfieldID field(JNIEnv* env, jobject player);
jobject blank(JNIEnv* env, jobject input);
void hold(JNIEnv* env, jobject player, const Keys& keys);
void release(JNIEnv* env);
}
