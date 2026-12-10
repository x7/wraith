#include "../module.h"
#include "../../jni/game.h"
#include "../../jni/packet_hold.h"

#include <chrono>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool);

Module create() {
    Module module;
    module.name = "Blink";
    module.category = "Movement";
    module.description = "Holds your packets and lets them all through at once";
    module.settings.push_back(make_mode("Direction", {"Outbound", "Inbound", "Both"}));
    Setting duration = make_slider("Max Duration", 3.0f, 0.5f, 10.0f, 0.5f);
    duration.suffix = "s";
    module.settings.push_back(duration);
    module.update = update;

    return module;
}

RegisterModule registration(create);

enum class Direction {
    Outbound,
    Inbound,
    Both
};

using Clock = std::chrono::steady_clock;

bool was_on = false;
Clock::time_point started;

bool expired(Module& module, bool on) {
    Clock::time_point now = Clock::now();
    started = on && !was_on ? now : started;
    float limit = module.setting("Max Duration")->float_val * 1000.0f;

    return on && std::chrono::duration_cast<std::chrono::milliseconds>(now - started).count() >= static_cast<long>(limit);
}

bool covers(Direction direction, int way) {
    return direction == Direction::Both || static_cast<int>(direction) == way;
}

void update(JNIEnv* env, Module& module, bool) {
    bool in_world = Game::instance().in_world(env);
    module.enabled = module.enabled && in_world;
    bool on = module.enabled && packet_hold::ready(env);

    if(expired(module, on)) {
        module.enabled = false;
        on = false;
    }

    Direction direction = static_cast<Direction>(module.setting("Direction")->mode_index);
    was_on = on;

    for(int way = 0; way < packet_hold::WayCount; way++) {
        packet_hold::claim(env, packet_hold::kBlink, way, on && covers(direction, way), in_world);
    }
}
}
}
