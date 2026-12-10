#include "weapons.h"
#include "../module.h"
#include "../../jni/player.h"

#include <algorithm>
#include <vector>

namespace wraith::weapons {
namespace {
struct WeaponType {
    const char* name;
    bool on;
    std::vector<int> ids;
};

const WeaponType kTypes[] = {
    {"Sword", true, {267, 268, 272, 276, 283}},
    {"Axe", true, {258, 271, 275, 279, 286}},
    {"Pickaxe", false, {257, 270, 274, 278, 285}},
    {"Shovel", false, {256, 269, 273, 277, 284}},
    {"Hoe", false, {290, 291, 292, 293, 294}},
    {"Stick", false, {280}},
    {"Fishing Rod", false, {346}},
};

Module create() {
    Module module;
    module.name = "Weapons";
    module.category = "Combat";
    module.description = "Picks which items count as weapons";
    module.bind_only = true;

    for(const WeaponType& type : kTypes) {
        module.settings.push_back(make_toggle(type.name, type.on));
    }

    return module;
}

RegisterModule registration(create);

bool enabled_type(const WeaponType& type) {
    Module* module = ModuleManager::instance().find("Weapons");
    Setting* setting = module ? module->setting(type.name) : nullptr;

    return setting && setting->bool_val;
}
}

bool is_weapon(int id) {
    for(const WeaponType& type : kTypes) {
        if(std::find(type.ids.begin(), type.ids.end(), id) != type.ids.end()) {
            return enabled_type(type);
        }
    }

    return false;
}

bool holding(JNIEnv* env, jobject player) {
    return is_weapon(player::held_item(env, player));
}
}
