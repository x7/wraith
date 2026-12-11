#include "ghost_hand.h"
#include "../module.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/mouse_over_patch.h"
#include "../../jni/player.h"

#include <string>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Ghost Hand";
    module.category = "Utility";
    module.description = "Lets you hit, break and interact through the entities you pick";
    module.settings.push_back(make_toggle("Teammates", true));
    module.settings.push_back(make_toggle("Non-Players", true));
    module.settings.push_back(make_toggle("All Players", false));
    module.update = update;

    return module;
}

RegisterModule registration(create);

using mouse_over_patch::Instruction;

const char* kFilterSig = "(Ljava/util/List;)V";
const std::string kListReturn = ")Ljava/util/List;";

bool active = false;
bool piercing = false;
bool teammates = true;
bool non_players = true;
bool all_players = false;
jmethodID to_array = nullptr;
jmethodID remove_mid = nullptr;

bool passes_through(JNIEnv* env, jobject self, jobject entity) {
    if(player::kind_of(env, entity) != player::Kind::Player) {
        return piercing || (active && non_players);
    }

    return active && (all_players || (teammates && player::same_team(env, self, entity)));
}

void JNICALL native_filter(JNIEnv* env, jclass, jobject list) {
    jobject self = (active || piercing) && list && to_array ? Game::instance().local_player(env) : nullptr;
    auto items = self ? static_cast<jobjectArray>(env->CallObjectMethod(list, to_array)) : nullptr;
    jsize len = items && !jni_util::clear(env) ? env->GetArrayLength(items) : 0;

    for(jsize idx = 0; idx < len; idx++) {
        jobject entity = env->GetObjectArrayElement(items, idx);

        if(entity && passes_through(env, self, entity)) {
            env->CallBooleanMethod(list, remove_mid, entity);
        }

        jni_util::drop(env, {entity});
    }

    jni_util::clear(env);
    jni_util::drop(env, {items, self});
}

bool lists_entities(const Instruction& ins) {
    bool returns_list = ins.desc.size() > kListReturn.size() && ins.desc.compare(ins.desc.size() - kListReturn.size(), kListReturn.size(), kListReturn) == 0;

    return ins.op == 0xB6 && returns_list && ins.desc.rfind("(L", 0) == 0 && ins.desc.rfind("(Ljava/lang/Class;", 0) != 0;
}

std::vector<uint8_t> filter_list(class_patch::ClassWriter& writer, uint16_t helper) {
    uint16_t filter = writer.method_ref(helper, "ghost_filter", kFilterSig);

    return {0x59, 0xB8, static_cast<uint8_t>(filter >> 8), static_cast<uint8_t>(filter)};
}

mouse_over_patch::RegisterPart part({
    {},
    {{"ghost", lists_entities, filter_list}},
    {{"ghost_filter", kFilterSig, reinterpret_cast<void*>(native_filter)}},
});

void learn_list(JNIEnv* env) {
    jclass list_class = env->FindClass("java/util/List");
    to_array = jni_util::method_id(env, list_class, "toArray", "()[Ljava/lang/Object;");
    remove_mid = jni_util::method_id(env, list_class, "remove", "(Ljava/lang/Object;)Z");
    jni_util::drop(env, {list_class});
}

bool filter_ready(JNIEnv* env, bool on) {
    if(on && !to_array) {
        learn_list(env);
    }

    return on && to_array && remove_mid && mouse_over_patch::apply(env);
}

void update(JNIEnv* env, Module& module, bool) {
    teammates = module.setting("Teammates")->bool_val;
    non_players = module.setting("Non-Players")->bool_val;
    all_players = module.setting("All Players")->bool_val;
    active = filter_ready(env, module.enabled);
}
}

void ghost_hand::pierce_entities(JNIEnv* env, bool on) {
    piercing = filter_ready(env, on);
}
}
