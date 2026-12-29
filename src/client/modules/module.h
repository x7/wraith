#pragma once

#include <jni.h>
#include <string>
#include <vector>

namespace wraith {
enum class SettingType {
    Toggle,
    Mode,
    Slider,
    Range
};

struct Setting {
    std::string name;
    SettingType type = SettingType::Toggle;
    bool bool_val = false;
    std::vector<std::string> modes;
    int mode_index = 0;
    float float_val = 0.0f;
    float high_val = 0.0f;
    float min_val = 0.0f;
    float max_val = 100.0f;
    float step = 1.0f;
    std::string suffix;
    std::string visible_if;
    int visible_mode = -1;
};

struct Module {
    std::string name;
    std::string category;
    std::string description;
    bool enabled = false;
    bool bind_only = false;
    bool hold_bind = false;
    int keybind = 0;
    std::vector<Setting> settings;
    void (*update)(JNIEnv* env, Module& module, bool playing) = nullptr;
    void (*render)(Module& module) = nullptr;

    float toggle_anim = 0.0f;
    float hover_anim = 0.0f;
    float settings_anim = 0.0f;
    bool settings_open = false;

    bool held_by_bind() const {
        return hold_bind && keybind != 0;
    }

    Setting* setting(const std::string& setting_name) {
        for(Setting& setting : settings) {
            if(setting.name == setting_name) {
                return &setting;
            }
        }

        return nullptr;
    }
};

Setting make_toggle(const std::string& name, bool on);
Setting make_mode(const std::string& name, const std::vector<std::string>& modes);
Setting make_slider(const std::string& name, float value, float min, float max, float step = 1.0f);
Setting make_range(const std::string& name, float low, float high, float min, float max, float step = 1.0f);
float random_between(float low, float high);
float random_gaussian(float mean, float spread);
float random_in_range(const Setting& range);

struct RegisterModule {
    explicit RegisterModule(Module (*create)());
};

class ModuleManager {
public:
    static ModuleManager& instance();

    void init();
    void restore_defaults();
    void update(JNIEnv* env, bool in_game);
    std::vector<std::string> categories() const;
    std::vector<Module*> modules_in(const std::string& category);
    Module* find(const std::string& name);

    std::vector<Module>& all() {
        return modules;
    }

private:
    ModuleManager() = default;

    std::vector<Module> modules;
};
}
