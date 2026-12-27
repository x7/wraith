#pragma once

#include <jni.h>

namespace wraith::swing {
constexpr unsigned kHitSelect = 1u << 0;
constexpr unsigned kDisplacement = 1u << 1;

enum class Choice {
    Send,
    Drop,
    Fake
};

using Check = Choice (*)(JNIEnv* env, jobject self);

bool ready(JNIEnv* env, jobject self);
void use(JNIEnv* env, unsigned owner, bool on);
void add_check(Check check, int order);
void send(JNIEnv* env, jobject self);
}
