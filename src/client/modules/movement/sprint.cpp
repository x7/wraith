#include "../module.h"
#include "../../input/input.h"
#include "../../jni/jni_util.h"
#include "../../jni/mc_mappings.h"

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

jfieldID pressed_fid = nullptr;
bool was_enabled = false;

void update(JNIEnv* env, Module& module, bool playing) {
    jobject sprint_key = Input::instance().keybind("key.sprint");
    jclass keybind_class = sprint_key && !pressed_fid ? env->GetObjectClass(sprint_key) : nullptr;
    bool released = was_enabled && !module.enabled;
    was_enabled = module.enabled;

    if(keybind_class) {
        pressed_fid = jni_util::field_id(env, keybind_class, McNames::instance().keybind_pressed_field, "Z");
        env->DeleteLocalRef(keybind_class);
    }

    if(!sprint_key || !pressed_fid) {
        return;
    }

    if(released) {
        env->SetBooleanField(sprint_key, pressed_fid, JNI_FALSE);
    }

    if(module.enabled && playing) {
        env->SetBooleanField(sprint_key, pressed_fid, JNI_TRUE);
    }
}
}
}
