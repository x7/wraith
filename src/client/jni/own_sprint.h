#pragma once

#include <jni.h>

namespace wraith::own_sprint {
bool ready(JNIEnv* env, jobject self);
void keep(JNIEnv* env, bool on);
}
