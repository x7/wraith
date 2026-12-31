#pragma once

#include <jni.h>

namespace wraith::click_lock {
void take(JNIEnv* env);
void release(JNIEnv* env);
bool click(JNIEnv* env);
bool clear(JNIEnv* env);
}
