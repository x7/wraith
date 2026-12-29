#include "../module.h"
#include "../../input/input.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"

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

    bool moving = false;

    for(const char* description : kMoveKeys) {
        jobject key = input.keybind(description);
        moving = moving || (key && input.keybind_held(env, key));
    }

    bool grounded = player::on_ground(env, player);
    bool jumping = grounded && input.held(env, "key.jump");
    bool knocked = player::hurt_time(env, player) > 0;
    pending_stop = (pending_stop || was_moving) && !moving && !knocked && !jumping;
    was_moving = moving;

    if(pending_stop && grounded) {
        const double still[2] = {0.0, 0.0};
        player::set_horizontal_motion(env, player, still);
        pending_stop = false;
    }

    env->DeleteLocalRef(player);
}
}
}
