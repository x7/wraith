#include "../module.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"

#include <cmath>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Fast Accel";
    module.category = "Movement";
    module.description = "Gets you up to full speed faster when you start moving";
    Setting boost = make_slider("Boost", 50.0f, 0.0f, 100.0f, 5.0f);
    boost.suffix = "%";
    module.settings.push_back(boost);
    module.update = update;

    return module;
}

RegisterModule registration(create);

constexpr double kGroundFriction = 0.546;
constexpr double kMinGain = 0.005;
constexpr double kMaxTop = 0.3;

bool tracking = false;
bool was_grounded = false;
double seen[2] = {};

void boost(double motion[2], double boost_pct) {
    double speed = std::hypot(motion[0], motion[1]);
    double gain = speed - kGroundFriction * std::hypot(seen[0], seen[1]);
    double top = gain / (1.0 - kGroundFriction);

    if(gain < kMinGain || top > kMaxTop || speed >= top) {
        return;
    }

    double scale = (speed + (top - speed) * boost_pct) / speed;
    motion[0] *= scale;
    motion[1] *= scale;
}

void update(JNIEnv* env, Module& module, bool playing) {
    jobject self = module.enabled && playing ? Game::instance().local_player(env) : nullptr;
    double motion[2];

    if(!self || !player::horizontal_motion(env, self, motion)) {
        tracking = false;
        jni_util::drop(env, {self});

        return;
    }

    bool ticked = tracking && (motion[0] != seen[0] || motion[1] != seen[1]);
    bool grounded = player::on_ground(env, self);

    if(ticked && grounded && was_grounded && player::hurt_time(env, self) == 0) {
        boost(motion, module.setting("Boost")->float_val / 100.0);
        player::set_horizontal_motion(env, self, motion);
    }

    was_grounded = ticked ? grounded : was_grounded;
    seen[0] = motion[0];
    seen[1] = motion[1];
    tracking = true;
    env->DeleteLocalRef(self);
}
}
}
