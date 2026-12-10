#include "friends.h"
#include "../module.h"
#include "../../input/input.h"
#include "../../jni/chat.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"

#include <algorithm>
#include <cctype>

namespace wraith::friends {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Friends";
    module.category = "Utility";
    module.description = "Middle click a player to add or remove them as a friend";
    module.settings.push_back(make_toggle("Notify", true));
    module.update = update;

    return module;
}

RegisterModule registration(create);

std::vector<std::string> names;
bool was_held = false;

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });

    return text;
}

std::vector<std::string>::iterator find_name(const std::string& name) {
    std::string wanted = lower(name);

    return std::find_if(names.begin(), names.end(), [&](const std::string& entry) {
        return lower(entry) == wanted;
    });
}

bool middle_pressed(JNIEnv* env) {
    Input& input = Input::instance();
    jobject pick = input.keybind("key.pickItem");
    bool held = pick && input.keybind_held(env, pick);
    bool pressed = held && !was_held;
    was_held = held;

    return pressed;
}

std::string target_name(JNIEnv* env) {
    Game& game = Game::instance();
    jobject over = game.mouse_over(env);
    jobject entity = over && game.hit_of(env, over) == Hit::Entity ? game.hit_entity(env, over) : nullptr;
    bool is_player = entity && player::kind_of(env, entity) == player::Kind::Player;
    std::string name = is_player ? player::name(env, entity) : "";
    jni_util::drop(env, {entity, over});

    return name;
}

void update(JNIEnv* env, Module& module, bool playing) {
    jobject screen = module.enabled && playing ? Game::instance().current_screen(env) : nullptr;
    bool pressed = module.enabled && playing && !screen && middle_pressed(env);
    std::string name = pressed ? target_name(env) : "";
    jni_util::drop(env, {screen});

    if(name.empty()) {
        return;
    }

    bool added = toggle(name);

    if(module.setting("Notify")->bool_val) {
        std::string change = added ? "§fAdded §a" + name + "§f to friends" : "§fRemoved §c" + name + "§f from friends";
        chat::queue("§b[§dWraith§b] " + change);
    }
}
}

bool is_friend(const std::string& name) {
    return find_name(name) != names.end();
}

bool toggle(const std::string& name) {
    auto found = find_name(name);

    if(found != names.end()) {
        names.erase(found);

        return false;
    }

    names.push_back(name);

    return true;
}

const std::vector<std::string>& all() {
    return names;
}

void replace(const std::vector<std::string>& list) {
    names = list;
}
}
