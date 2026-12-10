#include "../module.h"
#include "../../jni/packet_hold.h"

namespace wraith {
namespace {
void update(JNIEnv*, Module& module, bool) {
    packet_hold::set_ping_fix(module.enabled);
}

Module create() {
    Module module;
    module.name = "Ping Fix";
    module.category = "Utility";
    module.description = "Keeps your real ping showing while modules hold your packets";
    module.update = update;

    return module;
}

RegisterModule registration(create);
}
}
