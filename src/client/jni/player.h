#pragma once

#include <jni.h>
#include <string>

namespace wraith::player {
constexpr int kHotbarSize = 9;

enum Rotation {
    Pitch,
    Yaw,
    PrevPitch,
    PrevYaw,
    RotationCount
};

enum class Kind {
    Other,
    Player,
    Mob,
    Animal
};

struct StackInfo {
    int id = -1;
    int count = 0;
    int damage = 0;
    int max_damage = 0;
};

struct Rotations {
    std::string method;
    std::string names[RotationCount];
    jfieldID fids[RotationCount] = {};
};

bool sprinting(JNIEnv* env, jobject player);
bool sneaking(JNIEnv* env, jobject player);
bool on_ground(JNIEnv* env, jobject player);
bool against_wall(JNIEnv* env, jobject player);
bool invisible(JNIEnv* env, jobject entity);
bool can_see(JNIEnv* env, jobject self, jobject entity);
bool horizontal_motion(JNIEnv* env, jobject entity, double out[2]);
void set_horizontal_motion(JNIEnv* env, jobject entity, const double motion[2]);
int hurt_time(JNIEnv* env, jobject player);
int entity_id(JNIEnv* env, jobject entity);
bool is_living(JNIEnv* env, jobject entity);
Kind kind_of(JNIEnv* env, jobject entity);
bool kind_wanted(Kind kind, bool mobs, bool animals);
char team_colour(JNIEnv* env, jobject player);
std::string name(JNIEnv* env, jobject player);
bool same_team(JNIEnv* env, jobject player, jobject other);
jobject world(JNIEnv* env);
int item_id(JNIEnv* env, jobject item);
const Rotations* rotations(JNIEnv* env, jobject entity);
void sync_reported(JNIEnv* env, jobject player);
void stale_reported(JNIEnv* env, jobject player);
bool view_angles(JNIEnv* env, jobject entity, float partial, float& yaw, float& pitch);
jobject settings(JNIEnv* env);
float mouse_step(JNIEnv* env);
jfieldID view_field(JNIEnv* env);
int view_mode(JNIEnv* env);
int use_count(JNIEnv* env, jobject player);
bool clear_use(JNIEnv* env, jobject player);
jobjectArray entities(JNIEnv* env, jobject world);
bool bounds(JNIEnv* env, jobject entity, double min[3], double max[3]);
bool health(JNIEnv* env, jobject entity, float& hp, float& max);
jobject equipment(JNIEnv* env, jobject entity, int slot);
bool stack_info(JNIEnv* env, jobject stack, StackInfo& info);
int held_slot(JNIEnv* env, jobject player);
void select_slot(JNIEnv* env, jobject player, int slot);
jobject hotbar_stack(JNIEnv* env, jobject player, int slot);
jobject item_of(JNIEnv* env, jobject stack);
int slot_item(JNIEnv* env, jobject player, int slot);
int held_item(JNIEnv* env, jobject player);
jobject box_of(JNIEnv* env, jobject entity);
jobject block_under(JNIEnv* env, jobject mouse_over);
}
