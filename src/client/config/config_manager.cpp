#include "config_manager.h"
#include "../core/log.h"
#include "../gui/gui.h"
#include "../modules/module.h"
#include "../modules/utility/friends.h"
#include "../platform/desktop.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <sys/stat.h>

namespace fs = std::filesystem;

namespace wraith {
namespace {
void write_setting(std::ostringstream& out, const Setting& setting) {
    out << ",\n    \"" << setting.name << "\": ";

    switch(setting.type) {
    case SettingType::Toggle:
        out << (setting.bool_val ? "true" : "false");
        break;
    case SettingType::Mode:
        out << setting.mode_index;
        break;
    case SettingType::Slider:
        out << setting.float_val;
        break;
    case SettingType::Range:
        out << setting.float_val << ",\n    \"" << setting.name << " Max\": " << setting.high_val;
        break;
    }
}

std::string friends_json() {
    std::string out = "[";

    for(const std::string& name : friends::all()) {
        out += (out.size() > 1 ? ", \"" : "\"") + name + "\"";
    }

    return out + "]";
}

std::vector<std::string> parse_friends(const std::string& value) {
    std::vector<std::string> names;
    size_t start = value.find('"');

    while(start != std::string::npos) {
        size_t end = value.find('"', start + 1);

        if(end == std::string::npos) {
            break;
        }

        names.push_back(value.substr(start + 1, end - start - 1));
        start = value.find('"', end + 1);
    }

    return names;
}

float read_number(const std::string& value) {
    std::istringstream stream(value);
    float number = 0.0f;
    stream >> number;

    return number;
}

float snap_slider(const Setting& setting, float value) {
    if(setting.step > 0.0f) {
        value = std::round(value / setting.step) * setting.step;
    }

    return std::clamp(value, setting.min_val, setting.max_val);
}

bool read_value(Module& module, const std::string& key, const std::string& value) {
    bool is_max_key = key.size() > 4 && key.compare(key.size() - 4, 4, " Max") == 0;
    Setting* setting = module.setting(key);
    Setting* range = !setting && is_max_key ? module.setting(key.substr(0, key.size() - 4)) : nullptr;
    float number = read_number(value);

    if(key == "enabled" || key == "hold") {
        bool& flag = key == "enabled" ? module.enabled : module.hold_bind;
        flag = value == "true";

        return true;
    }

    if(key == "keybind") {
        module.keybind = std::atoi(value.c_str());

        return true;
    }

    if(range && range->type == SettingType::Range) {
        range->high_val = std::max(snap_slider(*range, number), range->float_val);

        return true;
    }

    if(!setting) {
        return false;
    }

    bool is_slider = setting->type == SettingType::Slider || setting->type == SettingType::Range;
    int last_mode = std::max(static_cast<int>(setting->modes.size()) - 1, 0);
    setting->bool_val = setting->type == SettingType::Toggle ? value == "true" : setting->bool_val;
    setting->mode_index = setting->type == SettingType::Mode ? std::clamp(static_cast<int>(number), 0, last_mode) : setting->mode_index;
    setting->float_val = is_slider ? snap_slider(*setting, number) : setting->float_val;
    setting->high_val = setting->type == SettingType::Range ? setting->float_val : setting->high_val;

    return true;
}
}

ConfigManager::ConfigManager() {
    std::ifstream file(profiles_dir() + "/.binds");
    std::string line;

    while(std::getline(file, line)) {
        size_t tab = line.find('\t');
        int key = tab == std::string::npos ? 0 : std::atoi(line.substr(0, tab).c_str());
        std::string name = tab == std::string::npos ? "" : line.substr(tab + 1);

        if(!name.empty() && key != 0 && fs::exists(profile_path(name))) {
            binds[name] = key;
        }
    }
}

ConfigManager& ConfigManager::instance() {
    static ConfigManager instance;

    return instance;
}

std::string ConfigManager::profiles_dir() {
    const char* home = std::getenv(
#ifdef _WIN32
            "USERPROFILE"
#else
            "HOME"
#endif
        );
    fs::path dir = fs::path(home ? home : "/tmp") / ".wraith" / "profiles";
    fs::create_directories(dir);

    return dir.string();
}

std::string ConfigManager::profile_path(const std::string& name) {
    return profiles_dir() + "/" + name + ".json";
}

std::time_t ConfigManager::profile_modified(const std::string& name) {
    struct stat info;

    return stat(profile_path(name).c_str(), &info) == 0 ? info.st_mtime : 0;
}

int ConfigManager::profile_bind(const std::string& name) {
    auto found = binds.find(name);

    return found == binds.end() ? 0 : found->second;
}

void ConfigManager::set_profile_bind(const std::string& name, int key) {
    binds.erase(profile_for_bind(key));
    binds.erase(name);

    if(key != 0) {
        binds[name] = key;
    }

    std::ofstream file(profiles_dir() + "/.binds", std::ios::trunc);

    for(const auto& [profile, bound_key] : binds) {
        file << bound_key << '\t' << profile << '\n';
    }
}

std::string ConfigManager::profile_for_bind(int key) {
    for(const auto& [name, bound_key] : binds) {
        if(key != 0 && bound_key == key) {
            return name;
        }
    }

    return "";
}

void ConfigManager::open_profiles_folder() {
#if defined(__APPLE__) || defined(_WIN32)
    native::open_folder(profiles_dir());
#else
    std::string command = "xdg-open \"" + profiles_dir() + "\" &";
    std::system(command.c_str());
#endif
}

bool ConfigManager::save(const std::string& name) {
    profiles_dirty = true;

    if(name.empty()) {
        return false;
    }

    std::ostringstream out;
    bool first = true;
    out << "{\n";

    for(const Module& module : ModuleManager::instance().all()) {
        out << (first ? "" : ",\n");
        out << "  \"" << module.name << "\": {\n";
        out << "    \"enabled\": " << (module.enabled ? "true" : "false");
        out << ",\n    \"keybind\": " << module.keybind;
        out << ",\n    \"hold\": " << (module.hold_bind ? "true" : "false");
        first = false;

        for(const Setting& setting : module.settings) {
            write_setting(out, setting);
        }

        out << "\n  }";
    }

    out << (first ? "" : ",\n") << "  \"gui_x\": " << Gui::instance().position().x;
    out << ",\n  \"gui_y\": " << Gui::instance().position().y;
    out << ",\n  \"friends\": " << friends_json();
    out << "\n}\n";

    std::ofstream file(profile_path(name));

    if(!file.is_open()) {
        return false;
    }

    file << out.str();
    current_profile = name;
    wraith_log << "[Wraith] Saved profile: " << name << std::endl;

    return true;
}

bool ConfigManager::load(const std::string& name) {
    std::ifstream file(profile_path(name));
    std::string line;
    Module* module = nullptr;
    bool in_module = false;
    bool parsed = false;
    bool has_position = false;
    ImVec2 gui_position = Gui::instance().position();
    int stale = 0;

    while(std::getline(file, line)) {
        size_t key_start = line.find('"');
        size_t key_end = key_start == std::string::npos ? key_start : line.find("\":", key_start + 1);

        if(key_end == std::string::npos) {
            in_module = in_module && line.find('}') == std::string::npos;
            continue;
        }

        std::string key = line.substr(key_start + 1, key_end - key_start - 1);
        std::string value = line.substr(key_end + 2);
        value.erase(std::remove(value.begin(), value.end(), ' '), value.end());
        value.erase(std::remove(value.begin(), value.end(), ','), value.end());

        if(!parsed) {
            ModuleManager::instance().restore_defaults();
        }

        parsed = true;

        if(value == "{") {
            in_module = true;
            module = ModuleManager::instance().find(key);

            if(!module) {
                wraith_log << "[Wraith] Config: dropping removed module " << key << std::endl;
                stale++;
            }

            continue;
        }

        if(!in_module && key == "friends") {
            friends::replace(parse_friends(value));
            continue;
        }

        if(!in_module && (key == "gui_x" || key == "gui_y")) {
            float& axis = key == "gui_x" ? gui_position.x : gui_position.y;
            axis = read_number(value);
            has_position = true;
            continue;
        }

        if(in_module && module && !read_value(*module, key, value)) {
            wraith_log << "[Wraith] Config: dropping " << module->name << "." << key << std::endl;
            stale++;
        }
    }

    if(!parsed) {
        return false;
    }

    if(has_position) {
        Gui::instance().set_position(gui_position);
    }

    if(name == "default") {
        Gui::instance().center();
    }

    if(stale > 0) {
        save(name);
    }

    current_profile = name;
    wraith_log << "[Wraith] Loaded profile: " << name << std::endl;

    return true;
}

bool ConfigManager::remove(const std::string& name) {
    profiles_dirty = true;
    set_profile_bind(name, 0);
    std::string path = profile_path(name);

    if(!fs::exists(path)) {
        return false;
    }

    fs::remove(path);

    if(current_profile == name) {
        current_profile.clear();
    }

    wraith_log << "[Wraith] Deleted profile: " << name << std::endl;

    return true;
}

const std::vector<std::string>& ConfigManager::list_profiles() {
    if(!profiles_dirty) {
        return profile_cache;
    }

    profiles_dirty = false;
    profile_cache.clear();

    for(const auto& entry : fs::directory_iterator(profiles_dir())) {
        if(entry.is_regular_file() && entry.path().extension() == ".json") {
            profile_cache.push_back(entry.path().stem().string());
        }
    }

    std::sort(profile_cache.begin(), profile_cache.end());
    auto default_profile = std::find(profile_cache.begin(), profile_cache.end(), "default");

    if(default_profile != profile_cache.end()) {
        std::rotate(profile_cache.begin(), default_profile, default_profile + 1);
    }

    return profile_cache;
}
}
