#include "../module.h"
#include "../../jni/mouse_over_patch.h"

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Hitboxes";
    module.category = "Combat";
    module.description = "Makes other players easier to hit";
    module.settings.push_back(make_slider("Expand", 0.3f, 0.05f, 1.0f, 0.05f));
    module.update = update;

    return module;
}

RegisterModule registration(create);

using mouse_over_patch::Instruction;

bool loads_entity(unsigned char op) {
    return op == 0x19 || (op >= 0x2A && op <= 0x2D);
}

bool stores_float(unsigned char op) {
    return op == 0x38 || (op >= 0x43 && op <= 0x46);
}

bool reads_border(const Instruction& ins) {
    return ins.op == 0xB6 && ins.desc == "()F" && loads_entity(ins.prev) && stores_float(ins.next);
}

std::vector<uint8_t> plus_expand(class_patch::ClassWriter& writer, uint16_t helper) {
    uint16_t expand = writer.field_ref(helper, "expand", "F");

    return {0xB2, static_cast<uint8_t>(expand >> 8), static_cast<uint8_t>(expand), 0x62};
}

mouse_over_patch::RegisterPart part({
    {{"expand", "F", 0.0, nullptr}},
    {{"border", reads_border, plus_expand}},
});

void update(JNIEnv* env, Module& module, bool) {
    bool on = module.enabled && mouse_over_patch::apply(env);
    mouse_over_patch::set(env, "expand", on ? module.setting("Expand")->float_val : 0.0f);
}
}
}
