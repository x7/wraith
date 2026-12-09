#include "../module.h"
#include "../../jni/mouse_over_patch.h"

#include <algorithm>
#include <chrono>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Reach";
    module.category = "Combat";
    module.description = "Lets you hit players from further away";
    module.settings.push_back(make_range("Range", 3.2f, 3.5f, 3.0f, 6.0f, 0.05f));
    module.update = update;

    return module;
}

RegisterModule registration(create);

using mouse_over_patch::Instruction;

bool reads_reach(const Instruction& ins) {
    return (ins.op == 0x14 && ins.number == mouse_over_patch::kVanillaReach) || (ins.op == 0xB2 && ins.name == "reach" && ins.desc == "D");
}

bool reads_block_reach(const Instruction& ins) {
    return ins.op == 0xB6 && ins.desc == "()F" && ins.next == 0x8D;
}

std::vector<uint8_t> at_least_reach(class_patch::ClassWriter& writer, uint16_t helper) {
    uint16_t reach = writer.field_ref(helper, "reach", "D");
    uint16_t max = writer.method_ref(writer.class_ref("java/lang/Math"), "max", "(FF)F");

    return {
        0xB2, static_cast<uint8_t>(reach >> 8), static_cast<uint8_t>(reach),
        0x90,
        0xB8, static_cast<uint8_t>(max >> 8), static_cast<uint8_t>(max),
    };
}

mouse_over_patch::RegisterPart part({
    {{"reach", "D", mouse_over_patch::kVanillaReach, reads_reach}},
    {{"block", reads_block_reach, at_least_reach}},
});

using Clock = std::chrono::steady_clock;

float current = 3.0f;
Clock::time_point next_roll;

void update(JNIEnv* env, Module& module, bool) {
    bool on = module.enabled && mouse_over_patch::apply(env);

    if(!on) {
        mouse_over_patch::set(env, "reach", mouse_over_patch::kVanillaReach);

        return;
    }

    Setting& range = *module.setting("Range");
    Clock::time_point now = Clock::now();

    if(now >= next_roll) {
        current = random_in_range(range);
        next_roll = now + std::chrono::milliseconds(static_cast<int>(random_between(250.0f, 650.0f)));
    }

    current = std::clamp(current, range.float_val, std::max(range.float_val, range.high_val));
    mouse_over_patch::set(env, "reach", current);
}
}
}
