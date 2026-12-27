#pragma once

#include <imgui.h>
#include <jni.h>

namespace wraith::world_render {
constexpr int kBoxEdges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};

struct View {
    double cam[3];
    float partial;
    bool through;
};

using Draw = void (*)(JNIEnv* env, const View& view);
using Overlay = void (*)(ImDrawList* draw_list);
using FrameStart = void (*)(JNIEnv* env);

bool ready(JNIEnv* env, Draw draw);
bool prepare(JNIEnv* env);
bool overlay(JNIEnv* env, Overlay fn, bool on_top = false);
bool frame_start(JNIEnv* env, FrameStart fn);
bool hud_covered(JNIEnv* env);
void refresh_terrain(JNIEnv* env);
bool position(JNIEnv* env, jobject entity, float partial, double out[3]);
void place(JNIEnv* env, jobject entity, const double pos[3]);
bool shown_bounds(JNIEnv* env, jobject entity, float partial, double min[3], double max[3]);
bool project(const double point[3], float& x, float& y, float* depth = nullptr);
void set_depth(ImDrawList* draw_list, float depth);
bool draw_in_world(Overlay fn);
bool eye(double out[3]);
bool modelview(float out[16]);
float tan_half_fov();

void begin_lines(bool through, float thickness);
void end_lines();
void begin_strip(bool through, float thickness);
void color(const float rgb[3], float alpha);
void vertex(double x, double y, double z);
void box(const double min[3], const double max[3]);
}
