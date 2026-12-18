#include "../module.h"
#include "../../core/log.h"
#include "../../input/input.h"
#include "../../jni/class_patch.h"
#include "../../jni/game.h"
#include "../../jni/inventory.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../utility/pacer.h"

#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Inventory Walk";
    module.category = "Movement";
    module.description = "Lets you move while an inventory or chest is open";
    Setting click_pause = make_range("Click Pause", 150.0f, 300.0f, 0.0f, 800.0f, 10.0f);
    click_pause.suffix = "ms";
    module.settings.push_back(click_pause);
    module.settings.push_back(make_toggle("In Chests", true));
    module.settings.push_back(make_toggle("Sprint", false));
    module.update = update;

    return module;
}

RegisterModule registration(create);

const char* const kMoveKeys[] = {"key.forward", "key.back", "key.left", "key.right", "key.jump"};

const char* kKeepSig = "(Ljava/lang/Object;)Z";

Pacer clicked;
bool keep_sprint = false;
Module* walk_module = nullptr;
jvmtiEnv* patcher = nullptr;
jclass helper = nullptr;
bool gate = false;
jclass keybind_class = nullptr;
std::string helper_name;
std::string unpress_name;
bool patch_tried = false;

jobject walkable(JNIEnv* env, Module& module, jobject self) {
    jobject screen = self ? Game::instance().current_screen(env) : nullptr;
    jobject container = inventory::screen_container(env, self, screen);
    jni_util::drop(env, {screen});

    if(container && !module.setting("In Chests")->bool_val && !inventory::own_inventory(env, self, container)) {
        jni_util::drop(env, {container});

        return nullptr;
    }

    return container;
}

bool kept_key(JNIEnv* env, jobject key) {
    Input& input = Input::instance();
    bool kept = env->IsSameObject(key, input.keybind("key.sprint"));

    for(const char* description : kMoveKeys) {
        kept = kept || env->IsSameObject(key, input.keybind(description));
    }

    return kept;
}

bool opening_walkable(JNIEnv* env) {
    jobject self = Game::instance().local_player(env);
    jobject container = self ? walkable(env, *walk_module, self) : nullptr;
    bool ok = container != nullptr;
    jni_util::drop(env, {container, self});

    return ok;
}

jboolean JNICALL native_keep(JNIEnv* env, jclass, jobject key) {
    bool on = walk_module && walk_module->enabled && walk_module->setting("Sprint")->bool_val;

    return on && kept_key(env, key) && opening_walkable(env) ? JNI_TRUE : JNI_FALSE;
}

bool clears_key(const std::vector<class_patch::Instruction>& code) {
    const unsigned char shape[] = {0x2A, 0x03, 0xB5, 0x2A, 0x03, 0xB5, 0xB1};

    if(code.size() != 7) {
        return false;
    }

    for(size_t idx = 0; idx < code.size(); idx++) {
        if(code[idx].op != shape[idx]) {
            return false;
        }
    }

    return code[2].desc != code[5].desc;
}

void learn_unpress(JNIEnv* env, jclass cls) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, cls)) {
        bool candidate = method.sig == "()V" && !(method.mods & (jni_util::kNoBody | jni_util::kStatic));

        if(candidate && clears_key(class_patch::live_code(patcher, cls, method.id))) {
            unpress_name = method.name;
            return;
        }
    }
}

std::vector<unsigned char> prefix_keep(const unsigned char* data, size_t length) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, unpress_name, "()V", info);

    if(!code_pos) {
        return {};
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t keep_ref = pool.method_ref(pool.class_ref(helper_name), "keep", kKeepSig);
    std::vector<uint8_t> prefix = {
        0x2A,
        0xB8, static_cast<uint8_t>(keep_ref >> 8), static_cast<uint8_t>(keep_ref),
        0x99, 0x00, 0x04,
        0xB1,
    };

    return class_patch::insert_prefix(data, length, info, code_pos, pool, gate ? class_patch::gated(pool, helper_name, prefix) : prefix, 1);
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(redefined && helper && env->IsSameObject(redefined, keybind_class)) {
        class_patch::hand_back(jvmti, prefix_keep(data, static_cast<size_t>(length)), new_length, new_data);
    }
}

void setup_patch(JNIEnv* env) {
    jobject forward = Input::instance().keybind("key.forward");
    patch_tried = forward != nullptr;
    patcher = forward ? class_patch::create(env, on_class_file) : nullptr;

    if(!patcher) {
        return;
    }

    jclass cls = env->GetObjectClass(forward);
    keybind_class = static_cast<jclass>(env->NewGlobalRef(cls));
    env->DeleteLocalRef(cls);
    learn_unpress(env, keybind_class);
    helper_name = jni_util::class_name(patcher, keybind_class) + "$InventoryWalk";
    helper = unpress_name.empty() ? nullptr : class_patch::native_helper(env, keybind_class, helper_name, {
        {"keep", kKeepSig, reinterpret_cast<void*>(native_keep)},
    });
    gate = class_patch::has_gate(env, helper);
    bool ok = helper && class_patch::retransform(env, patcher, keybind_class);
    wraith_log << "[Wraith] Inventory Walk: keep keys=" << ok << std::endl;
}

void press(JNIEnv* env, const char* description, bool down) {
    Input& input = Input::instance();
    jobject key = input.keybind(description);

    if(key) {
        input.set_keybind_down(env, key, down);
    }
}

void sprint(JNIEnv* env, Module& module, bool paused) {
    Input& input = Input::instance();
    keep_sprint = keep_sprint && input.held(env, "key.forward");
    bool wanted = module.setting("Sprint")->bool_val && (keep_sprint || input.held(env, "key.sprint"));
    press(env, "key.sprint", wanted && !paused);
}

void update(JNIEnv* env, Module& module, bool) {
    Input& input = Input::instance();
    walk_module = &module;

    if(!patch_tried) {
        setup_patch(env);
    }

    class_patch::set_gate(env, helper, module.enabled && module.setting("Sprint")->bool_val);

    jobject self = module.enabled ? Game::instance().local_player(env) : nullptr;
    jobject container = walkable(env, module, self);
    bool walking = container != nullptr;
    jni_util::drop(env, {container});

    if(!walking) {
        keep_sprint = self && player::sprinting(env, self);
        jni_util::drop(env, {self});
        return;
    }

    if(input.raw_mouse_clicked(0) || input.raw_mouse_clicked(1)) {
        clicked.schedule(*module.setting("Click Pause"));
    }

    bool paused = !clicked.due();
    jni_util::drop(env, {self});

    for(const char* description : kMoveKeys) {
        press(env, description, !paused && input.held(env, description));
    }

    sprint(env, module, paused);
}
}
}
