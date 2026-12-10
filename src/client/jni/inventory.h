#pragma once

#include <jni.h>
#include <string>

namespace wraith::inventory {
constexpr int kPlayerSlots = 36;
constexpr int kArmorFirst = 5;
constexpr int kMainFirst = 9;
constexpr int kHotbarFirst = 36;

enum class Click {
    Pickup = 0,
    QuickMove = 1,
    Swap = 2,
    Throw = 4
};

bool ready(JNIEnv* env, jobject player);
jobject screen_container(JNIEnv* env, jobject player, jobject screen);
bool own_inventory(JNIEnv* env, jobject player, jobject container);
int slot_count(JNIEnv* env, jobject container);
jobject slot_stack(JNIEnv* env, jobject container, int slot);
bool click(JNIEnv* env, jobject player, jobject container, int slot, int button, Click mode);
bool close(JNIEnv* env, jobject player);
int enchant_level(JNIEnv* env, jobject stack, int id);
jobject dropped_stack(JNIEnv* env, jobject player, jobject entity);
std::string display_name(JNIEnv* env, jobject stack);
}
