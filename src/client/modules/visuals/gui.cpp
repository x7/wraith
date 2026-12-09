#include "../module.h"

namespace wraith {
namespace {
Module create() {
    Module module;
    module.name = "GUI";
    module.category = "Visuals";
    module.description = "ClickGUI for module settings";
    module.bind_only = true;
    module.settings.push_back(make_toggle("Allow Input", false));

    return module;
}

RegisterModule registration(create);
}
}
