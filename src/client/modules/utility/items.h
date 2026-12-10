#pragma once

#include <jni.h>

namespace wraith::items {
enum class Kind {
    Other,
    Junk,
    Sword,
    Axe,
    Pickaxe,
    Shovel,
    Bow,
    Helmet,
    Chestplate,
    Leggings,
    Boots,
    Block,
    Gapple,
    Count
};

struct Item {
    Kind kind = Kind::Other;
    float score = 0.0f;
    int count = 0;
};

Item describe(JNIEnv* env, jobject stack);
bool is_gear(Kind kind);
bool is_armor(Kind kind);
int armor_index(Kind kind);
}
