#include "module.h"

#include <algorithm>

namespace wraith {
ModuleManager& ModuleManager::instance() {
    static ModuleManager manager;

    return manager;
}

void ModuleManager::init() {
    Module gui;
    gui.name = "GUI";
    gui.category = "Visuals";
    gui.description = "ClickGUI for module settings";
    gui.bind_only = true;

    Setting allow_input;
    allow_input.name = "Allow Input";
    gui.settings.push_back(allow_input);

    Module notifications;
    notifications.name = "Notifications";
    notifications.category = "Visuals";
    notifications.description = "Pops up when a module turns on or off";
    notifications.enabled = true;

    modules = {gui, notifications};
}

std::vector<std::string> ModuleManager::categories() const {
    std::vector<std::string> found;

    for(const Module& module : modules) {
        if(std::find(found.begin(), found.end(), module.category) == found.end()) {
            found.push_back(module.category);
        }
    }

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
