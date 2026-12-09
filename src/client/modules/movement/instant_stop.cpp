#include "../module.h"
#include "../../input/input.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/mc_mappings.h"

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Instant Stop";
    module.category = "Movement";
    module.description = "Instantly stops horizontal movement when keys released";
    module.update = update;

    return module;
}

RegisterModule registration(create);

const char* const kMoveKeys[] = {"key.forward", "key.back", "key.left", "key.right"};

bool resolved = false;
jfieldID motion_x_fid = nullptr;
jfieldID motion_z_fid = nullptr;
jfieldID on_ground_fid = nullptr;
jfieldID hurt_time_fid = nullptr;

bool was_moving = false;
bool pending_stop = false;

void update(JNIEnv* env, Module& module, bool playing) {
    Input& input = Input::instance();
    jobject player = module.enabled && playing ? Game::instance().local_player(env) : nullptr;

    if(!player) {
        was_moving = false;
        pending_stop = false;

        return;
    }

    if(!resolved) {
        McNames& names = McNames::instance();
        jclass player_class = env->GetObjectClass(player);
        motion_x_fid = jni_util::field_id(env, player_class, names.motion_x_field, "D");
        motion_z_fid = jni_util::field_id(env, player_class, names.motion_z_field, "D");
        on_ground_fid = jni_util::field_id(env, player_class, names.on_ground_field, "Z");
        hurt_time_fid = jni_util::field_id(env, player_class, names.hurt_time_field, "I");
        resolved = true;
        env->DeleteLocalRef(player_class);
    }

    bool moving = false;

    for(const char* description : kMoveKeys) {
        jobject key = input.keybind(description);
        moving = moving || (key && input.keybind_held(env, key));
    }

    pending_stop = (pending_stop || was_moving) && !moving;
    was_moving = moving;
    bool can_stop = pending_stop && motion_x_fid && motion_z_fid && on_ground_fid;
    bool grounded = can_stop && env->GetBooleanField(player, on_ground_fid);
    bool knocked = hurt_time_fid && env->GetIntField(player, hurt_time_fid) > 0;

    if(grounded && !knocked) {
        env->SetDoubleField(player, motion_x_fid, 0.0);
        env->SetDoubleField(player, motion_z_fid, 0.0);
        pending_stop = false;
    }

    env->DeleteLocalRef(player);
}
}
}
