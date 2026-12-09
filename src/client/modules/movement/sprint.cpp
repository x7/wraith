#include "../module.h"
#include "../../input/input.h"

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Sprint";
    module.category = "Movement";
    module.description = "Automatically sprints when moving forward";
    module.update = update;

    return module;
}

RegisterModule registration(create);

bool was_enabled = false;

void update(JNIEnv* env, Module& module, bool playing) {
    Input& input = Input::instance();
    jobject sprint_key = input.keybind("key.sprint");
    bool released = was_enabled && !module.enabled;
    was_enabled = module.enabled;

    if(!sprint_key) {
        return;
    }

    if(released) {
        input.set_keybind_down(env, sprint_key, false);
    }

    if(module.enabled && playing) {
        input.set_keybind_down(env, sprint_key, true);
    }
}
}
}
