#include "../module.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/mc_mappings.h"

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "No Hit Delay";
    module.category = "Utility";
    module.description = "Removes the attack cooldown";
    module.update = update;

    return module;
}

RegisterModule registration(create);

bool resolved = false;
jfieldID click_counter_fid = nullptr;

void update(JNIEnv* env, Module& module, bool playing) {
    jobject minecraft = Game::instance().minecraft();

    if(!module.enabled || !playing || !minecraft) {
        return;
    }

    if(!resolved) {
        jclass minecraft_class = env->GetObjectClass(minecraft);
        click_counter_fid = jni_util::field_id(env, minecraft_class, McNames::instance().left_click_counter_field, "I");
        resolved = true;
        env->DeleteLocalRef(minecraft_class);
    }

    jint counter = click_counter_fid ? env->GetIntField(minecraft, click_counter_fid) : 0;

    if(counter > 0) {
        env->SetIntField(minecraft, click_counter_fid, 0);
    }
}
}
}
