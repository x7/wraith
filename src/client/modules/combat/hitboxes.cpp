#include "../module.h"
#include "../../jni/mouse_over_patch.h"

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Hitboxes";
    module.category = "Combat";
    module.description = "Makes other players easier to hit";
    module.settings.push_back(make_slider("Expand", 0.3f, 0.05f, 1.0f, 0.05f));
    module.update = update;

    return module;
}

RegisterModule registration(create);

void update(JNIEnv* env, Module& module, bool) {
    bool on = module.enabled && mouse_over_patch::apply(env);
    mouse_over_patch::set_expand(env, on ? module.setting("Expand")->float_val : 0.0f);
}
}
}
