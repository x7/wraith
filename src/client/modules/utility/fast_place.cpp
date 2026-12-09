#include "../module.h"
#include "../../input/input.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/mc_mappings.h"
#include "../../jni/player.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Fast Place";
    module.category = "Utility";
    module.description = "Places blocks faster";
    module.settings.push_back(make_range("CPS", 12.0f, 16.0f, 5.0f, 20.0f));
    module.update = update;

    return module;
}

RegisterModule registration(create);

using Clock = std::chrono::steady_clock;

struct Hook {
    std::string base;
    std::string name;
    std::string sig;
};

jfieldID delay_timer_fid = nullptr;
Hook block_hook;
Hook item_hook;
std::map<std::string, bool> interactable_blocks;
std::map<std::string, bool> block_items;

bool clicking = false;
int next_delay = 0;
Clock::time_point last_click;

Hook learn_hook(JNIEnv* env, jobject object) {
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    jclass base = jni_util::base_class(env, object);
    Hook hook;
    hook.base = jni_util::class_name(jvmti, base);

    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, base)) {
        bool forge_extra = method.name == "onItemUseFirst";
        bool on_use = !forge_extra && !(method.mods & jni_util::kStatic) && method.sig.size() > 5 && method.sig.compare(method.sig.size() - 5, 5, "FFF)Z") == 0;

        if(on_use) {
            hook.name = method.name;
            hook.sig = method.sig;
        }
    }

    env->DeleteLocalRef(base);

    return hook;
}

bool declares_method(jvmtiEnv* jvmti, jclass cls, const std::string& name, const std::string& sig) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, cls)) {
        if(method.name == name && method.sig == sig) {
            return true;
        }
    }

    return false;
}

bool overrides_hook(JNIEnv* env, jobject object, const Hook& hook) {
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    jclass cls = env->GetObjectClass(object);
    bool overrides = false;
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        if(jni_util::class_name(jvmti, current) == hook.base) {
            return true;
        }

        overrides = declares_method(jvmti, current, hook.name, hook.sig);

        return overrides;
    });
    env->DeleteLocalRef(cls);

    return overrides;
}

bool has_block_field(JNIEnv* env, jobject item) {
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    std::string block_sig = "L" + block_hook.base + ";";
    jclass cls = env->GetObjectClass(item);
    bool found = false;
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        for(const jni_util::FieldInfo& field : jni_util::fields_of(jvmti, current)) {
            found = found || field.sig == block_sig;
        }

        return found;
    });
    env->DeleteLocalRef(cls);

    return found;
}

bool cached_check(JNIEnv* env, jobject object, std::map<std::string, bool>& cache, bool (*check)(JNIEnv*, jobject)) {
    jclass cls = env->GetObjectClass(object);
    std::string name = jni_util::class_name(jni_util::jvmti(env), cls);
    env->DeleteLocalRef(cls);
    auto cached = cache.find(name);

    if(cached != cache.end()) {
        return cached->second;
    }

    bool result = check(env, object);
    cache[name] = result;

    return result;
}

bool is_interactable(JNIEnv* env, jobject block) {
    return block_hook.name.empty() || overrides_hook(env, block, block_hook);
}

bool is_block_item(JNIEnv* env, jobject item) {
    if(item_hook.base.empty()) {
        item_hook = learn_hook(env, item);
    }

    return !item_hook.name.empty() && overrides_hook(env, item, item_hook) && has_block_field(env, item);
}

bool holding_block(JNIEnv* env, jobject player) {
    jobject stack = player::hotbar_stack(env, player, player::held_slot(env, player));
    jobject item = player::item_of(env, stack);
    bool places = item && cached_check(env, item, block_items, is_block_item);
    jni_util::drop(env, {item, stack});

    return places;
}

bool can_fast_place(JNIEnv* env, jobject player) {
    Game& game = Game::instance();
    jobject mouse_over = game.mouse_over(env);

    if(!mouse_over || game.hit_of(env, mouse_over) != Hit::Block) {
        jni_util::drop(env, {mouse_over});

        return false;
    }

    if(!delay_timer_fid) {
        jclass minecraft_class = env->GetObjectClass(game.minecraft());
        delay_timer_fid = jni_util::field_id(env, minecraft_class, McNames::instance().right_click_delay_field, "I");
        env->DeleteLocalRef(minecraft_class);
    }

    jobject block = delay_timer_fid ? player::block_under(env, mouse_over) : nullptr;

    if(block && block_hook.base.empty()) {
        block_hook = learn_hook(env, block);
    }

    bool allowed = block && !cached_check(env, block, interactable_blocks, is_interactable) && holding_block(env, player);
    jni_util::clear(env);
    jni_util::drop(env, {block, mouse_over});

    return allowed;
}

void update(JNIEnv* env, Module& module, bool playing) {
    Input& input = Input::instance();
    jobject use = input.keybind("key.use");
    bool mouse_down = input.raw_mouse_down(1);
    jobject player = module.enabled && playing && mouse_down && use ? Game::instance().local_player(env) : nullptr;
    bool should_place = player && input.can_click_keybinds() && can_fast_place(env, player);
    jni_util::drop(env, {player});

    if(clicking && !should_place && use) {
        input.set_keybind_down(env, use, mouse_down);
    }

    Clock::time_point now = Clock::now();

    if(should_place && !clicking) {
        next_delay = static_cast<int>(1000.0f / random_in_range(*module.setting("CPS")));
        last_click = now;
    }

    clicking = should_place;

    if(!clicking) {
        return;
    }

    jobject minecraft = Game::instance().minecraft();

    if(env->GetIntField(minecraft, delay_timer_fid) < 4) {
        env->SetIntField(minecraft, delay_timer_fid, 4);
    }

    auto since_last = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_click).count();

    if(since_last < next_delay) {
        return;
    }

    input.click_keybind(env, use);
    float base = 1000.0f / random_in_range(*module.setting("CPS"));
    last_click = now;
    next_delay = static_cast<int>(std::max(random_gaussian(base, base * 0.08f), 25.0f));
}
}
}
