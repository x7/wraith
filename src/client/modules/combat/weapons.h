#pragma once

#include <jni.h>

namespace wraith::weapons {
bool is_weapon(int id);
bool holding(JNIEnv* env, jobject player);
}
