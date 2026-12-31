#pragma once

#include <array>

#include <jni.h>

namespace wraith::placing {
using Cell = std::array<int, 3>;

struct Face {
    Cell target;
    Cell support;
    int axis;
    int side;
};

struct Dir {
    int axis;
    int side;
};

constexpr double kEyeHeight = 1.62;
constexpr double kInset = 0.001;
constexpr double kReach = 4.5;
constexpr Dir kDirs[] = {{1, 1}, {0, 1}, {0, -1}, {2, 1}, {2, -1}, {1, -1}};

Face face_on(const Cell& target, const Dir& dir);
bool intersects(const Cell& cell, const double min[3], const double max[3]);
double face_plane(const Face& face);
void face_point(const Face& face, const float spread[2], double out[3]);
double distance(const double a[3], const double b[3]);
bool usable_face(JNIEnv* env, jobject self, jobject world, const Face& face, const float spread[2], const double eye[3]);
bool hold_block(JNIEnv* env, jobject self);
bool look_hit(const Face& face, const double eye[3], double hit[3]);
void nearest_spread(const Face& face, const double eye[3], const float look[2], float limit, float spread[2]);
float turn_cost(const Face& face, const float spread[2], const double eye[3], const float look[2]);
bool looking_at(const Face& face, const double eye[3]);
void facing(JNIEnv* env, jobject self, float out[2]);
void click(JNIEnv* env);
void drop_clicks(JNIEnv* env);
}
