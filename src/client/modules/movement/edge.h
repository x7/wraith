#pragma once

#include <jni.h>

namespace wraith::edge {
enum class Probe {
    Center,
    Footprint
};

enum class Space {
    Open,
    Filled,
    Unknown
};

bool ready(JNIEnv* env, jobject self, jobject world);
Space space(JNIEnv* env, jobject self, jobject world, const double min[3], const double max[3]);
bool open_below(JNIEnv* env, jobject self, jobject world, double dx, double dz, Probe probe);
bool looking_down(JNIEnv* env, jobject self);
bool solid(JNIEnv* env, jobject self, jobject world, const int cell[3]);

class Sneak {
public:
    void hold(JNIEnv* env, bool down, bool force_up);

private:
    bool holding = false;
};
}
