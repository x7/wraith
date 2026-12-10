#pragma once

#include <imgui.h>
#include <jni.h>

namespace wraith::world_render {
struct View {
    double cam[3];
    float partial;
    bool through;
};

using Draw = void (*)(JNIEnv* env, const View& view);
using Overlay = void (*)(ImDrawList* draw_list);

bool ready(JNIEnv* env, Draw draw);
bool overlay(JNIEnv* env, Overlay fn);
bool hud_covered(JNIEnv* env);
bool position(JNIEnv* env, jobject entity, float partial, double out[3]);
bool shown_bounds(JNIEnv* env, jobject entity, float partial, double min[3], double max[3]);
bool project(const double point[3], float& x, float& y);
bool eye(double out[3]);
float tan_half_fov();

void begin_lines(bool through, float thickness);
void end_lines();
void begin_strip(bool through, float thickness);
void color(const float rgb[3], float alpha);
void vertex(double x, double y, double z);
void box(const double min[3], const double max[3]);
}
