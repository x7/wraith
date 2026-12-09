#include "../module.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/mc_mappings.h"

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "No Jump Delay";
    module.category = "Movement";
    module.description = "Removes the delay between jumps";
    module.update = update;

    return module;
}

RegisterModule registration(create);

bool resolved = false;
jfieldID jump_ticks_fid = nullptr;

void update(JNIEnv* env, Module& module, bool playing) {
    if(!module.enabled || !playing) {
        return;
    }

    jobject player = Game::instance().local_player(env);

    if(!player) {
        return;
    }

    if(!resolved) {
        jclass player_class = env->GetObjectClass(player);
        jump_ticks_fid = jni_util::field_id(env, player_class, McNames::instance().jump_ticks_field, "I");
        resolved = true;
        env->DeleteLocalRef(player_class);
    }

    if(jump_ticks_fid && env->GetIntField(player, jump_ticks_fid) > 0) {
        env->SetIntField(player, jump_ticks_fid, 0);
    }

    env->DeleteLocalRef(player);
}
}
}
