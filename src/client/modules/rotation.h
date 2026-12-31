#pragma once

#include "../jni/player.h"

#include <jni.h>

namespace wraith::rotation {
struct Spring {
    float vel = 0.0f;
};

struct Feel {
    float pull;
    float rate;
};

constexpr Feel kTurn = {40.0f, 360.0f};
constexpr Feel kLock = {130.0f, 1440.0f};
constexpr Feel kReturn = {100.0f, 1080.0f};
constexpr Feel kPlace = {150.0f, 1800.0f};

float wrap(float angle);
float glide(Spring& spring, float diff, float speed, float dt, const Feel& feel);
float quantize(float value);
void refresh_step(JNIEnv* env);
void turn_by(JNIEnv* env, jobject self, const player::Rotations& rot, float yaw, float pitch);

void angles_to(const double eye[3], const double point[3], float& yaw, float& pitch);
bool wish(JNIEnv* env, float yaw, double out[2]);
void walk(JNIEnv* env, const double dir[2], float yaw);
void stop_walk(JNIEnv* env);

bool aim(JNIEnv* env, jobject self, float yaw, float pitch, float h, float v, const Feel& feel, bool keep_move = true, bool urgent = false);
bool flick(JNIEnv* env, jobject self, float yaw);
void unflick(JNIEnv* env);
void face(JNIEnv* env, jobject self, float yaw, float pitch);
void hold();
void straighten(const double delta[3]);
void brake(const double delta[3]);
void shift(float yaw, float pitch);
bool active();
float camera_yaw();
float camera_pitch();
float real_yaw();
float real_pitch();
float sent_yaw();
float sent_pitch();
float gap();
void end_frame(JNIEnv* env);
}
