#pragma once

#include <jni.h>

namespace wraith::edge {
enum class Probe {
    Center,
    Footprint
};

bool ready(JNIEnv* env, jobject self, jobject world);
bool open_below(JNIEnv* env, jobject self, jobject world, double dx, double dz, Probe probe);
bool looking_down(JNIEnv* env, jobject self);

class Sneak {
public:
    void hold(JNIEnv* env, bool down, bool force_up);

private:
    bool holding = false;
};
}
