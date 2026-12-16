#pragma once

#include "player.h"

#include <imgui.h>
#include <jni.h>

namespace wraith::item_icons {
struct Icon {
    bool valid = false;
    bool cube = false;
    jint gl = 0;
    float uv[4] = {};
    bool overlay = false;
    float over_uv[4] = {};
    ImU32 tint = 0;
};

bool learned();
void learn(JNIEnv* env, jobject stack);
void refresh(JNIEnv* env);
Icon for_stack(JNIEnv* env, jobject stack, const player::StackInfo& info);
Icon named(JNIEnv* env, const char* const (&names)[2]);
void draw(ImDrawList* draw_list, const Icon& icon, ImVec2 pos, float size, float fade);
}
