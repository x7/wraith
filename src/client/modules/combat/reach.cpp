#include "../module.h"
#include "../../jni/mouse_over_patch.h"

#include <algorithm>
#include <chrono>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Reach";
    module.category = "Combat";
    module.description = "Lets you hit players from further away";
    module.settings.push_back(make_range("Range", 3.2f, 3.5f, 3.0f, 6.0f, 0.05f));
    module.update = update;

    return module;
}

RegisterModule registration(create);

using Clock = std::chrono::steady_clock;

float current = 3.0f;
Clock::time_point next_roll;

void update(JNIEnv* env, Module& module, bool) {
    bool on = module.enabled && mouse_over_patch::apply(env);

    if(!on) {
        mouse_over_patch::set_reach(env, mouse_over_patch::kVanillaReach);

        return;
    }

    Setting& range = *module.setting("Range");
    Clock::time_point now = Clock::now();

    if(now >= next_roll) {
        current = random_in_range(range);
        next_roll = now + std::chrono::milliseconds(static_cast<int>(random_between(250.0f, 650.0f)));
    }

    current = std::clamp(current, range.float_val, std::max(range.float_val, range.high_val));
    mouse_over_patch::set_reach(env, current);
}
}
}
