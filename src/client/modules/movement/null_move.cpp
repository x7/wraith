#include "../module.h"
#include "../../input/input.h"

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Null Move";
    module.category = "Movement";
    module.description = "Opposite keys don't cancel, the last one pressed wins";
    module.update = update;

    return module;
}

RegisterModule registration(create);

struct Axis {
    const char* first;
    const char* second;
    bool first_down = false;
    bool second_down = false;
    bool second_newer = false;
    bool overriding = false;
};

Axis axes[] = {{"key.forward", "key.back"}, {"key.left", "key.right"}};

void update(JNIEnv* env, Module& module, bool playing) {
    Input& input = Input::instance();

    for(Axis& axis : axes) {
        jobject first_key = input.keybind(axis.first);
        jobject second_key = input.keybind(axis.second);

        if(!first_key || !second_key) {
            continue;
        }

        bool first_down = input.keybind_held(env, first_key);
        bool second_down = input.keybind_held(env, second_key);

        if(second_down && !axis.second_down) {
            axis.second_newer = true;
        }

        if(first_down && !axis.first_down) {
            axis.second_newer = false;
        }

        axis.first_down = first_down;
        axis.second_down = second_down;
        bool overriding = module.enabled && playing && first_down && second_down;

        if(overriding) {
            input.set_keybind_down(env, first_key, !axis.second_newer);
            input.set_keybind_down(env, second_key, axis.second_newer);
        }

        if(!overriding && axis.overriding) {
            input.set_keybind_down(env, first_key, first_down);
            input.set_keybind_down(env, second_key, second_down);
        }

        axis.overriding = overriding;
    }
}
}
}
