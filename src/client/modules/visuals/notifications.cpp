#include "../module.h"

namespace wraith {
namespace {
Module create() {
    Module module;
    module.name = "Notifications";
    module.category = "Visuals";
    module.description = "Pops up when a module turns on or off";
    module.enabled = true;

    return module;
}

RegisterModule registration(create);
}
}
