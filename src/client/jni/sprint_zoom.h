#pragma once

#include <jni.h>

namespace wraith::sprint_zoom {
void hold(JNIEnv* env, jobject self);
void release();
}
