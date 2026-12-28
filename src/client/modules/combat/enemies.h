#pragma once

#include <jni.h>

#include <set>

namespace wraith::enemies {
struct Nearby {
    double distance = -1.0;
    std::set<int> players;
};

Nearby nearby(JNIEnv* env, jobject self);
}
