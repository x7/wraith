#include "../module.h"
#include "../../jni/game.h"
#include "../../jni/inventory.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "items.h"
#include "pacer.h"

#include <algorithm>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool);

Module create() {
    Module module;
    module.name = "Chest Stealer";
    module.category = "Utility";
    module.description = "Takes items out of chests you open";
    Setting delay = make_range("Delay", 100.0f, 150.0f, 0.0f, 500.0f, 10.0f);
    delay.suffix = "ms";
    module.settings.push_back(delay);
    module.settings.push_back(make_toggle("Auto Close", true));
    module.settings.push_back(make_toggle("Ignore Junk", true));
    module.settings.push_back(make_toggle("Only Chests", true));
    module.update = update;

    return module;
}

RegisterModule registration(create);

constexpr int kSmallChest = 27;
constexpr int kLargeChest = 54;
constexpr int kKinds = static_cast<int>(items::Kind::Count);
constexpr int kArmorPieces = 4;
constexpr int kHelmetEquipment = 4;

Pacer pacer;
jobject seen = nullptr;
bool from_block = false;
bool done = false;
bool took = false;

bool on_block(JNIEnv* env) {
    Game& game = Game::instance();
    jobject over = game.mouse_over(env);
    bool block = over && game.hit_of(env, over) == Hit::Block;
    jni_util::drop(env, {over});

    return block;
}

void forget(JNIEnv* env) {
    jni_util::drop_global(env, {seen});
    seen = nullptr;
}

void note_open(JNIEnv* env, Module& module, jobject container) {
    if(seen && env->IsSameObject(seen, container)) {
        return;
    }

    forget(env);
    seen = env->NewGlobalRef(container);
    from_block = on_block(env);
    done = false;
    took = false;
    pacer.schedule(*module.setting("Delay"));
}

void raise(float best[kKinds], const items::Item& item) {
    int kind = static_cast<int>(item.kind);
    best[kind] = std::max(best[kind], item.score);
}

void worn_scores(JNIEnv* env, jobject self, float best[kKinds]) {
    for(int idx = 0; idx < kArmorPieces; idx++) {
        jobject stack = player::equipment(env, self, kHelmetEquipment - idx);
        raise(best, items::describe(env, stack));
        jni_util::drop(env, {stack});
    }
}

std::vector<items::Item> describe_all(JNIEnv* env, jobject container, int total) {
    std::vector<items::Item> all(total);

    for(int slot = 0; slot < total; slot++) {
        jobject stack = inventory::slot_stack(env, container, slot);
        all[slot] = items::describe(env, stack);
        jni_util::drop(env, {stack});
    }

    return all;
}

bool wanted(const items::Item& item, const float own[kKinds], const float chest[kKinds]) {
    int kind = static_cast<int>(item.kind);

    if(item.kind == items::Kind::Junk) {
        return false;
    }

    return !items::is_gear(item.kind) || (item.score > own[kind] && item.score >= chest[kind]);
}

int pick_slot(JNIEnv* env, jobject self, const std::vector<items::Item>& all, int chest, bool smart) {
    float own[kKinds] = {};
    float best[kKinds] = {};

    for(int slot = 0; slot < static_cast<int>(all.size()); slot++) {
        raise(slot < chest ? best : own, all[slot]);
    }

    if(smart) {
        worn_scores(env, self, own);
    }

    for(int slot = 0; slot < chest; slot++) {
        if(all[slot].count > 0 && (!smart || wanted(all[slot], own, best))) {
            return slot;
        }
    }

    return -1;
}

bool has_room(const std::vector<items::Item>& all, int chest) {
    return std::any_of(all.begin() + chest, all.end(), [](const items::Item& item) {
        return item.count == 0;
    });
}

bool steal(JNIEnv* env, Module& module, jobject self, jobject container) {
    int total = inventory::slot_count(env, container);
    int chest = total - inventory::kPlayerSlots;
    bool chest_sized = chest == kSmallChest || chest == kLargeChest;

    if(module.setting("Only Chests")->bool_val && (!from_block || !chest_sized)) {
        return false;
    }

    std::vector<items::Item> all = describe_all(env, container, total);
    int slot = has_room(all, chest) ? pick_slot(env, self, all, chest, module.setting("Ignore Junk")->bool_val) : -1;

    if(slot >= 0) {
        took = inventory::click(env, self, container, slot, 0, inventory::Click::QuickMove) || took;

        return true;
    }

    done = true;

    if(took && module.setting("Auto Close")->bool_val) {
        inventory::close(env, self);
    }

    return false;
}

jobject chest_open(JNIEnv* env, jobject self) {
    jobject screen = Game::instance().current_screen(env);
    jobject container = inventory::screen_container(env, self, screen);
    bool other = container && !inventory::own_inventory(env, self, container) && inventory::slot_count(env, container) > inventory::kPlayerSlots;
    jni_util::drop(env, {screen});

    if(other) {
        return container;
    }

    jni_util::drop(env, {container});

    return nullptr;
}

void update(JNIEnv* env, Module& module, bool) {
    jobject self = module.enabled ? Game::instance().local_player(env) : nullptr;
    jobject container = self ? chest_open(env, self) : nullptr;

    if(!container) {
        forget(env);
        jni_util::drop(env, {self});

        return;
    }

    note_open(env, module, container);

    if(!done && pacer.due() && steal(env, module, self, container)) {
        pacer.schedule(*module.setting("Delay"));
    }

    jni_util::drop(env, {container, self});
}
}
}
