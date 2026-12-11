#include "../module.h"
#include "../../jni/camera_split.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Freelook";
    module.category = "Visuals";
    module.description = "Hold to look around without turning";
    module.hold_bind = true;
    module.update = update;

    return module;
}

RegisterModule registration(create);

jfieldID view_fid = nullptr;
jint saved_view = 0;

void set_view(JNIEnv* env, jint view) {
    jobject options = player::settings(env);

    if(options) {
        env->SetIntField(options, view_fid, view);
    }

    jni_util::drop(env, {options});
}

bool usable(JNIEnv* env, jobject player) {
    if(!view_fid) {
        view_fid = player::view_field(env);
    }

    return view_fid && camera_split::ready(env, player);
}

void update(JNIEnv* env, Module& module, bool) {
    jobject player = module.enabled ? Game::instance().local_player(env) : nullptr;
    bool want = player && usable(env, player);
    bool looking = camera_split::held(camera_split::kFreelook);

    if(want && !looking) {
        saved_view = player::view_mode(env);
        set_view(env, 1);
        camera_split::hold(env, player, camera_split::kFreelook, true);
    }

    if(!want && looking) {
        camera_split::hold(env, player, camera_split::kFreelook, false);
        set_view(env, saved_view);
    }

    jni_util::drop(env, {player});
}
}
}
