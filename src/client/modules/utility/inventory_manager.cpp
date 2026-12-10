#include "../module.h"
#include "../../jni/game.h"
#include "../../jni/inventory.h"
#include "../../jni/jni_util.h"
#include "items.h"
#include "pacer.h"

#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool);

struct SlotRule {
    const char* setting;
    items::Kind kind;
    int fallback;
};

const SlotRule kRules[] = {
    {"Sword Slot", items::Kind::Sword, 1},
    {"Pickaxe Slot", items::Kind::Pickaxe, 0},
    {"Axe Slot", items::Kind::Axe, 0},
    {"Bow Slot", items::Kind::Bow, 0},
    {"Blocks Slot", items::Kind::Block, 0},
    {"Gapple Slot", items::Kind::Gapple, 0},
};

Setting slot_setting(const SlotRule& rule) {
    Setting setting = make_mode(rule.setting, {"Off", "1", "2", "3", "4", "5", "6", "7", "8", "9"});
    setting.mode_index = rule.fallback;

    return setting;
}

Module create() {
    Module module;
    module.name = "Inventory Manager";
    module.category = "Utility";
    module.description = "Equips armor, sorts and cleans your inventory while it's open";
    Setting delay = make_range("Delay", 100.0f, 150.0f, 0.0f, 500.0f, 10.0f);
    delay.suffix = "ms";
    module.settings.push_back(delay);
    module.settings.push_back(make_toggle("Auto Armor", true));
    module.settings.push_back(make_toggle("Throw Junk", true));

    for(const SlotRule& rule : kRules) {
        module.settings.push_back(slot_setting(rule));
    }

    module.update = update;

    return module;
}

RegisterModule registration(create);

constexpr int kSlots = 45;
constexpr int kArmorSlots = 4;

struct Snapshot {
    items::Item item[kSlots];
};

Pacer pacer;
bool was_open = false;
bool finished = false;

float worth(const items::Item& item) {
    return items::is_gear(item.kind) ? item.score : static_cast<float>(item.count);
}

int best_slot(const Snapshot& snap, items::Kind kind) {
    int best = -1;

    for(int slot = inventory::kArmorFirst; slot < kSlots; slot++) {
        bool match = snap.item[slot].kind == kind && snap.item[slot].count > 0;

        if(match && (best < 0 || worth(snap.item[slot]) > worth(snap.item[best]))) {
            best = slot;
        }
    }

    return best;
}

Snapshot take_snapshot(JNIEnv* env, jobject container) {
    Snapshot snap;

    for(int slot = inventory::kArmorFirst; slot < kSlots; slot++) {
        jobject stack = inventory::slot_stack(env, container, slot);
        snap.item[slot] = items::describe(env, stack);
        jni_util::drop(env, {stack});
    }

    return snap;
}

bool equip_armor(JNIEnv* env, jobject self, jobject container, const Snapshot& snap, bool throw_junk) {
    for(int idx = 0; idx < kArmorSlots; idx++) {
        int worn = inventory::kArmorFirst + idx;
        int best = best_slot(snap, static_cast<items::Kind>(static_cast<int>(items::Kind::Helmet) + idx));

        if(best < 0 || best == worn) {
            continue;
        }

        if(snap.item[worn].count > 0) {
            return inventory::click(env, self, container, worn, 1, throw_junk ? inventory::Click::Throw : inventory::Click::QuickMove);
        }

        return inventory::click(env, self, container, best, 0, inventory::Click::QuickMove);
    }

    return false;
}

bool sort_hotbar(JNIEnv* env, Module& module, jobject self, jobject container, const Snapshot& snap) {
    bool claimed[9] = {};

    for(const SlotRule& rule : kRules) {
        int hotbar = module.setting(rule.setting)->mode_index - 1;

        if(hotbar < 0 || claimed[hotbar]) {
            continue;
        }

        claimed[hotbar] = true;
        int target = inventory::kHotbarFirst + hotbar;
        int best = best_slot(snap, rule.kind);
        bool placed = snap.item[target].kind == rule.kind && best >= 0 && worth(snap.item[target]) >= worth(snap.item[best]);

        if(best >= inventory::kMainFirst && !placed) {
            return inventory::click(env, self, container, best, hotbar, inventory::Click::Swap);
        }
    }

    return false;
}

bool throw_junk(JNIEnv* env, jobject self, jobject container, const Snapshot& snap) {
    for(int slot = inventory::kMainFirst; slot < kSlots; slot++) {
        const items::Item& item = snap.item[slot];
        bool worse = items::is_gear(item.kind) && best_slot(snap, item.kind) != slot;

        if(item.count > 0 && (item.kind == items::Kind::Junk || worse)) {
            return inventory::click(env, self, container, slot, 1, inventory::Click::Throw);
        }
    }

    return false;
}

bool act(JNIEnv* env, Module& module, jobject self, jobject container) {
    Snapshot snap = take_snapshot(env, container);
    bool junk = module.setting("Throw Junk")->bool_val;

    if(module.setting("Auto Armor")->bool_val && equip_armor(env, self, container, snap, junk)) {
        return true;
    }

    if(sort_hotbar(env, module, self, container, snap)) {
        return true;
    }

    return junk && throw_junk(env, self, container, snap);
}

jobject own_open(JNIEnv* env, jobject self) {
    jobject screen = Game::instance().current_screen(env);
    jobject container = inventory::screen_container(env, self, screen);
    bool own = container && inventory::own_inventory(env, self, container) && inventory::slot_count(env, container) == kSlots;
    jni_util::drop(env, {screen});

    if(own) {
        return container;
    }

    jni_util::drop(env, {container});

    return nullptr;
}

void update(JNIEnv* env, Module& module, bool) {
    jobject self = module.enabled ? Game::instance().local_player(env) : nullptr;
    jobject container = self ? own_open(env, self) : nullptr;
    Setting& delay = *module.setting("Delay");

    if(container && !was_open) {
        pacer.schedule(delay);
        finished = false;
    }

    was_open = container != nullptr;

    if(container && !finished && pacer.due()) {
        finished = !act(env, module, self, container);
        pacer.schedule(delay);
    }

    jni_util::drop(env, {container, self});
}
}
}
