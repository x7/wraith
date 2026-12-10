#include "../module.h"
#include "../../jni/game.h"
#include "../../jni/packet_hold.h"

#include <chrono>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool);

const char* kDelays[packet_hold::WayCount] = {"Outbound", "Inbound"};

Setting delay_slider(const char* name, float value) {
    Setting delay = make_slider(name, value, 0.0f, 1000.0f, 10.0f);
    delay.suffix = "ms";

    return delay;
}

Module create() {
    Module module;
    module.name = "Fake Lag";
    module.category = "Utility";
    module.description = "Delays your packets to fake lag";
    module.settings.push_back(make_mode("Mode", {"Static", "Pulse"}));
    module.settings.push_back(delay_slider(kDelays[packet_hold::Outbound], 200.0f));
    module.settings.push_back(delay_slider(kDelays[packet_hold::Inbound], 0.0f));
    module.update = update;

    return module;
}

RegisterModule registration(create);

enum class Mode {
    Static,
    Pulse
};

using Clock = std::chrono::steady_clock;

bool lagging[packet_hold::WayCount] = {};
Clock::time_point pulse_start[packet_hold::WayCount];

void lag_way(JNIEnv* env, Module& module, int way, bool on, bool in_world) {
    long delay = static_cast<long>(module.setting(kDelays[way])->float_val);
    bool wants = on && delay > 0;
    packet_hold::claim(env, packet_hold::kLag, way, wants, in_world);
    Clock::time_point now = Clock::now();
    pulse_start[way] = wants && !lagging[way] ? now : pulse_start[way];
    lagging[way] = wants;

    if(!wants) {
        return;
    }

    if(static_cast<Mode>(module.setting("Mode")->mode_index) == Mode::Static) {
        packet_hold::release_aged(env, packet_hold::kLag, way, delay);

        return;
    }

    if(std::chrono::duration_cast<std::chrono::milliseconds>(now - pulse_start[way]).count() >= delay) {
        packet_hold::release_aged(env, packet_hold::kLag, way, 0);
        pulse_start[way] = now;
    }
}

void update(JNIEnv* env, Module& module, bool) {
    bool in_world = Game::instance().in_world(env);
    module.enabled = module.enabled && in_world;
    bool on = module.enabled && packet_hold::ready(env);

    for(int way = 0; way < packet_hold::WayCount; way++) {
        lag_way(env, module, way, on, in_world);
    }
}
}
}
