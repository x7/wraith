#include "module.h"
#include "rotation.h"
#include "../jni/attack.h"
#include "../jni/camera_split.h"
#include "../jni/chunks.h"
#include "../jni/game.h"
#include "../jni/item_icons.h"
#include "../jni/jni_util.h"
#include "../jni/mouse_over_patch.h"
#include "../jni/packet_hold.h"
#include "../jni/player.h"
#include "../jni/world_render.h"
#include "model_yaw.h"

#include <algorithm>
#include <random>

namespace wraith {
namespace {
bool warmed_up = false;

void warm_up(JNIEnv* env, jobject player) {
    warmed_up = true;
    world_render::prepare(env);
    chunks::ready(env);
    camera_split::ready(env, player);
    mouse_over_patch::apply(env);
    packet_hold::ready(env);
    attack::ready(env, player);
    player::mouse_step(env);

    for(int slot = 0; !item_icons::learned() && slot < player::kHotbarSize; slot++) {
        jobject stack = player::hotbar_stack(env, player, slot);
        item_icons::learn(env, stack);
        jni_util::drop(env, {stack});
    }
}
}

std::vector<Module (*)()>& module_creators() {
    static std::vector<Module (*)()> creators;

    return creators;
}

RegisterModule::RegisterModule(Module (*create)()) {
    module_creators().push_back(create);
}

Setting make_toggle(const std::string& name, bool on) {
    Setting setting;
    setting.name = name;
    setting.bool_val = on;

    return setting;
}

Setting make_mode(const std::string& name, const std::vector<std::string>& modes) {
    Setting setting;
    setting.name = name;
    setting.type = SettingType::Mode;
    setting.modes = modes;

    return setting;
}

Setting make_slider(const std::string& name, float value, float min, float max, float step) {
    Setting setting = make_range(name, value, value, min, max, step);
    setting.type = SettingType::Slider;

    return setting;
}

Setting make_range(const std::string& name, float low, float high, float min, float max, float step) {
    Setting setting;
    setting.name = name;
    setting.type = SettingType::Range;
    setting.float_val = low;
    setting.high_val = high;
    setting.min_val = min;
    setting.max_val = max;
    setting.step = step;

    return setting;
}

std::mt19937& random_engine() {
    static std::mt19937 engine{std::random_device{}()};

    return engine;
}

float random_between(float low, float high) {
    return std::uniform_real_distribution<float>(low, high)(random_engine());
}

float random_gaussian(float mean, float spread) {
    return std::normal_distribution<float>(mean, spread)(random_engine());
}

float random_in_range(const Setting& range) {
    return random_between(range.float_val, std::max(range.high_val, range.float_val + 0.01f));
}

ModuleManager& ModuleManager::instance() {
    static ModuleManager manager;

    return manager;
}

void ModuleManager::init() {
    modules.clear();

    for(auto create : module_creators()) {
        modules.push_back(create());
    }
}

void ModuleManager::restore_defaults() {
    for(size_t i = 0; i < modules.size(); i++) {
        Module fresh = module_creators()[i]();
        modules[i].enabled = fresh.enabled;
        modules[i].hold_bind = fresh.hold_bind;
        modules[i].keybind = fresh.keybind;

        for(Setting& setting : modules[i].settings) {
            const Setting& original = *fresh.setting(setting.name);
            setting.bool_val = original.bool_val;
            setting.mode_index = original.mode_index;
            setting.float_val = original.float_val;
            setting.high_val = original.high_val;
        }
    }
}

void ModuleManager::update(JNIEnv* env, bool in_game) {
    Game& game = Game::instance();

    if(!env || !game.is_ready()) {
        return;
    }

    rotation::end_frame(env);
    model_yaw::end_frame(env);
    jobject player = in_game ? game.local_player(env) : nullptr;
    bool playing = player != nullptr;

    if(playing && !warmed_up) {
        warm_up(env, player);
    }

    jni_util::drop(env, {player});

    for(Module& module : modules) {
        if(module.update) {
            module.update(env, module, playing);
        }
    }
}

std::vector<std::string> ModuleManager::categories() const {
    std::vector<std::string> found = {"Combat", "Movement", "Visuals", "Utility"};

    for(const Module& module : modules) {
        if(std::find(found.begin(), found.end(), module.category) == found.end()) {
            found.push_back(module.category);
        }
    }

    found.erase(std::remove_if(found.begin(), found.end(), [this](const std::string& category) {
        return std::none_of(modules.begin(), modules.end(), [&](const Module& module) {
            return module.category == category;
        });
    }), found.end());

    return found;
}

std::vector<Module*> ModuleManager::modules_in(const std::string& category) {
    std::vector<Module*> found;

    for(Module& module : modules) {
        if(module.category == category) {
            found.push_back(&module);
        }
    }

    return found;
}

Module* ModuleManager::find(const std::string& name) {
    for(Module& module : modules) {
        if(module.name == name) {
            return &module;
        }
    }

    return nullptr;
}
}
