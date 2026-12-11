#include "../module.h"
#include "../utility/ghost_hand.h"
#include "../../jni/mouse_over_patch.h"

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Piercing";
    module.category = "Combat";
    module.description = "Lets your hits go through blocks and entities to reach players behind them";
    module.settings.push_back(make_toggle("Blocks", true));
    module.settings.push_back(make_toggle("Entities", true));
    module.update = update;

    return module;
}

RegisterModule registration(create);

using mouse_over_patch::Instruction;

bool loads_ref(unsigned char op) {
    return op == 0x19 || (op >= 0x2B && op <= 0x2D);
}

bool stores_double(unsigned char op) {
    return op == 0x39 || (op >= 0x47 && op <= 0x4A);
}

bool reads_block_distance(const Instruction& ins) {
    bool measures = ins.desc.rfind("(L", 0) == 0 && ins.desc.size() > 3 && ins.desc.compare(ins.desc.size() - 3, 3, ";)D") == 0;

    return ins.op == 0xB6 && measures && loads_ref(ins.prev) && stores_double(ins.next);
}

std::vector<uint8_t> at_least_reach(class_patch::ClassWriter& writer, uint16_t helper) {
    uint16_t pierce = writer.field_ref(helper, "pierce", "D");
    uint16_t reach = writer.field_ref(helper, "reach", "D");
    uint16_t max = writer.method_ref(writer.class_ref("java/lang/Math"), "max", "(DD)D");

    return {
        0xB2, static_cast<uint8_t>(pierce >> 8), static_cast<uint8_t>(pierce),
        0xB2, static_cast<uint8_t>(reach >> 8), static_cast<uint8_t>(reach),
        0x6B,
        0xB8, static_cast<uint8_t>(max >> 8), static_cast<uint8_t>(max),
    };
}

mouse_over_patch::RegisterPart part({
    {{"pierce", "D", 0.0, nullptr}},
    {{"block_distance", reads_block_distance, at_least_reach}},
});

void update(JNIEnv* env, Module& module, bool) {
    bool on = module.enabled && mouse_over_patch::apply(env);
    mouse_over_patch::set(env, "pierce", on && module.setting("Blocks")->bool_val ? 1.0 : 0.0);
    ghost_hand::pierce_entities(env, on && module.setting("Entities")->bool_val);
}
}
}
