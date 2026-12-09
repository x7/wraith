#pragma once

#include <jni.h>

namespace wraith::player {
constexpr int kHotbarSize = 9;

bool sprinting(JNIEnv* env, jobject player);
bool sneaking(JNIEnv* env, jobject player);
bool on_ground(JNIEnv* env, jobject player);
int hurt_time(JNIEnv* env, jobject player);
int held_slot(JNIEnv* env, jobject player);
void select_slot(JNIEnv* env, jobject player, int slot);
jobject hotbar_stack(JNIEnv* env, jobject player, int slot);
jobject item_of(JNIEnv* env, jobject stack);
jobject block_under(JNIEnv* env, jobject mouse_over);
}
