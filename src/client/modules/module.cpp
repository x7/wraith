#include "module.h"
#include "rotation.h"
#include "../jni/game.h"
#include "../jni/jni_util.h"
#include "model_yaw.h"

#include <algorithm>
#include <random>

namespace wraith {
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

void ModuleManager::update(JNIEnv* env, bool in_game) {
    Game& game = Game::instance();

    if(!env || !game.is_ready()) {
        return;
    }

    rotation::end_frame(env);
    model_yaw::end_frame(env);
    jobject player = in_game ? game.local_player(env) : nullptr;
    bool playing = player != nullptr;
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
