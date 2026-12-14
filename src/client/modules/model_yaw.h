#pragma once

#include <jni.h>

namespace wraith::model_yaw {
void show(JNIEnv* env, float degrees, int hold_ms);
void end_frame(JNIEnv* env);
}
