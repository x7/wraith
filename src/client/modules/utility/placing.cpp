#include "placing.h"
#include "../../input/input.h"
#include "../../jni/click_lock.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../movement/edge.h"
#include "../rotation.h"
#include "items.h"

#include <algorithm>
#include <cmath>

namespace wraith::placing {
namespace {
constexpr double kDegrees = 180.0 / 3.14159265358979323846;
constexpr double kOnFace = 0.01;

bool within_face(const Face& face, const double hit[3]) {
    for(int k = 0; k < 3; k++) {
        bool on_plane = k == face.axis && std::fabs(hit[k] - face_plane(face)) < kOnFace;
        bool across = k != face.axis && hit[k] >= face.support[k] - kOnFace && hit[k] <= face.support[k] + 1.0 + kOnFace;

        if(!on_plane && !across) {
            return false;
        }
    }

    return true;
}

bool cross_plane(const Face& face, const double eye[3], const float look[2], double hit[3], double& length) {
    double yaw = look[0] / kDegrees;
    double pitch = look[1] / kDegrees;
    double dir[3] = {-std::sin(yaw) * std::cos(pitch), -std::sin(pitch), std::cos(yaw) * std::cos(pitch)};

    if(std::fabs(dir[face.axis]) < kInset) {
        return false;
    }

    length = (face_plane(face) - eye[face.axis]) / dir[face.axis];

    for(int k = 0; k < 3; k++) {
        hit[k] = eye[k] + dir[k] * length;
    }

    return length > 0.0;
}
}

Face face_on(const Cell& target, const Dir& dir) {
    Face face = {target, target, dir.axis, dir.side};
    face.support[dir.axis] -= dir.side;

    return face;
}

bool intersects(const Cell& cell, const double min[3], const double max[3]) {
    for(int k = 0; k < 3; k++) {
        if(cell[k] >= max[k] - kInset || cell[k] + 1.0 <= min[k] + kInset) {
            return false;
        }
    }

    return true;
}

double face_plane(const Face& face) {
    return face.support[face.axis] + (face.side > 0 ? 1.0 : 0.0);
}

void face_point(const Face& face, const float spread[2], double out[3]) {
    int idx = 0;

    for(int k = 0; k < 3; k++) {
        bool across = k != face.axis;
        out[k] = across ? face.target[k] + 0.5 + spread[idx] : face_plane(face);
        idx += across ? 1 : 0;
    }
}

double distance(const double a[3], const double b[3]) {
    double sum = 0.0;

    for(int k = 0; k < 3; k++) {
        sum += (a[k] - b[k]) * (a[k] - b[k]);
    }

    return std::sqrt(sum);
}

bool usable_face(JNIEnv* env, jobject self, jobject world, const Face& face, const float spread[2], const double eye[3]) {
    double point[3];
    face_point(face, spread, point);
    bool facing = (eye[face.axis] - face_plane(face)) * face.side > kInset;

    return facing && distance(eye, point) <= kReach && edge::solid(env, self, world, face.support.data());
}

bool hold_block(JNIEnv* env, jobject self) {
    int slot = player::held_slot(env, self);
    int count = 0;
    jobject stack = player::hotbar_stack(env, self, slot);
    bool ready = items::placeable(env, stack, count);
    jni_util::drop(env, {stack});
    int next = ready ? slot : items::block_slot(env, self, slot);

    if(next >= 0 && next != slot) {
        player::select_slot(env, self, next);
    }

    return next >= 0;
}

bool look_hit(const Face& face, const double eye[3], double hit[3]) {
    const float look[2] = {rotation::sent_yaw(), rotation::sent_pitch()};
    double length = 0.0;

    return rotation::active() && cross_plane(face, eye, look, hit, length) && length <= kReach && within_face(face, hit);
}

void nearest_spread(const Face& face, const double eye[3], const float look[2], float limit, float spread[2]) {
    double hit[3];
    double length = 0.0;

    if(!cross_plane(face, eye, look, hit, length)) {
        std::copy(eye, eye + 3, hit);
    }

    int idx = 0;

    for(int k = 0; k < 3; k++) {
        if(k != face.axis) {
            spread[idx++] = std::clamp(static_cast<float>(hit[k] - face.target[k] - 0.5), -limit, limit);
        }
    }
}

float turn_cost(const Face& face, const float spread[2], const double eye[3], const float look[2]) {
    double point[3];
    float yaw = 0.0f;
    float pitch = 0.0f;
    face_point(face, spread, point);
    rotation::angles_to(eye, point, yaw, pitch);

    return std::fabs(rotation::wrap(yaw - look[0])) + std::fabs(pitch - look[1]);
}

bool looking_at(const Face& face, const double eye[3]) {
    double hit[3];

    return look_hit(face, eye, hit);
}

void facing(JNIEnv* env, jobject self, float out[2]) {
    const player::Rotations* rot = player::rotations(env, self);
    bool live = rotation::active() || !rot;
    out[0] = live ? rotation::sent_yaw() : env->GetFloatField(self, rot->fids[player::Yaw]);
    out[1] = live ? rotation::sent_pitch() : env->GetFloatField(self, rot->fids[player::Pitch]);
}

void click(JNIEnv* env) {
    if(click_lock::click(env)) {
        return;
    }

    Input& input = Input::instance();
    jobject use = input.keybind("key.use");

    if(use) {
        input.click_keybind(env, use);
        input.release_keybind(env, "key.use");
    }
}

void drop_clicks(JNIEnv* env) {
    if(click_lock::clear(env)) {
        return;
    }

    Input& input = Input::instance();
    jobject use = input.keybind("key.use");

    if(use) {
        input.clear_presses(env, use);
        input.release_keybind(env, "key.use");
    }
}
}
