#pragma once

#include <jni.h>

namespace wraith::anti_bot {
bool is_bot(JNIEnv* env, jobject entity);
}
