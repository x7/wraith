#include "items.h"
#include "../../jni/inventory.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"

#include <algorithm>
#include <vector>

namespace wraith::items {
namespace {
const std::vector<int> kFalling = {12, 13};

struct Tiered {
    Kind kind;
    int ids[5];
    float values[5];
};

struct Bonus {
    int enchant;
    float weight;
};

enum Enchant {
    Protection = 0,
    Sharpness = 16,
    Knockback = 19,
    FireAspect = 20,
    Efficiency = 32,
    Unbreaking = 34,
    Power = 48,
    Punch = 49,
    Flame = 50,
    Infinity = 51
};

constexpr int kBow = 261;
constexpr int kGapple = 322;
constexpr float kWear = 0.01f;

const Tiered kTiers[] = {
    {Kind::Sword, {268, 272, 267, 276, 283}, {4.0f, 5.0f, 6.0f, 7.0f, 4.0f}},
    {Kind::Axe, {271, 275, 258, 279, 286}, {3.0f, 4.0f, 5.0f, 6.0f, 3.0f}},
    {Kind::Pickaxe, {270, 274, 257, 278, 285}, {1.0f, 2.0f, 3.0f, 4.0f, 1.5f}},
    {Kind::Shovel, {269, 273, 256, 277, 284}, {1.0f, 2.0f, 3.0f, 4.0f, 1.5f}},
    {Kind::Helmet, {298, 302, 306, 310, 314}, {1.0f, 2.0f, 2.0f, 3.0f, 2.0f}},
    {Kind::Chestplate, {299, 303, 307, 311, 315}, {3.0f, 5.0f, 6.0f, 8.0f, 5.0f}},
    {Kind::Leggings, {300, 304, 308, 312, 316}, {2.0f, 4.0f, 5.0f, 6.0f, 3.0f}},
    {Kind::Boots, {301, 305, 309, 313, 317}, {1.0f, 1.0f, 2.0f, 3.0f, 1.0f}},
};

const std::vector<Bonus> kSwordBonus = {{Sharpness, 1.25f}, {FireAspect, 0.5f}, {Knockback, 0.1f}};
const std::vector<Bonus> kToolBonus = {{Efficiency, 0.5f}, {Sharpness, 0.3f}};
const std::vector<Bonus> kArmorBonus = {{Protection, 1.0f}, {Unbreaking, 0.05f}};
const std::vector<Bonus> kBowBonus = {{Power, 0.5f}, {Punch, 0.2f}, {Flame, 0.3f}, {Infinity, 0.4f}};

const std::vector<int> kJunk = {
    6, 31, 32, 37, 38, 39, 40, 106, 111, 175, 281, 287, 288, 289, 290, 291, 292, 293, 294, 295, 318, 334, 337, 344, 352, 353, 361, 362, 367, 375, 376,
};

const std::vector<int> kBlocks = {
    1, 2, 3, 4, 5, 12, 13, 17, 20, 24, 35, 45, 48, 49, 80, 82, 87, 95, 98, 121, 155, 159, 162, 168, 172, 179,
};

bool listed(const std::vector<int>& ids, int id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

float bonus(JNIEnv* env, jobject stack, const std::vector<Bonus>& bonuses) {
    float total = 0.0f;

    for(const Bonus& entry : bonuses) {
        total += inventory::enchant_level(env, stack, entry.enchant) * entry.weight;
    }

    return total;
}

const std::vector<Bonus>& bonuses_for(Kind kind) {
    if(kind == Kind::Sword) {
        return kSwordBonus;
    }

    if(kind == Kind::Bow) {
        return kBowBonus;
    }

    return is_armor(kind) ? kArmorBonus : kToolBonus;
}

Item tiered(int id) {
    for(const Tiered& tier : kTiers) {
        const int* end = tier.ids + 5;
        const int* hit = std::find(tier.ids, end, id);

        if(hit != end) {
            return {tier.kind, tier.values[hit - tier.ids], 1};
        }
    }

    return {id == kBow ? Kind::Bow : Kind::Other, id == kBow ? 1.0f : 0.0f, 1};
}

Kind plain_kind(int id) {
    if(id == kGapple) {
        return Kind::Gapple;
    }

    if(listed(kBlocks, id)) {
        return Kind::Block;
    }

    return listed(kJunk, id) ? Kind::Junk : Kind::Other;
}
}

bool is_armor(Kind kind) {
    return kind == Kind::Helmet || kind == Kind::Chestplate || kind == Kind::Leggings || kind == Kind::Boots;
}

bool is_gear(Kind kind) {
    return kind == Kind::Sword || kind == Kind::Axe || kind == Kind::Pickaxe || kind == Kind::Shovel || kind == Kind::Bow || is_armor(kind);
}

int armor_index(Kind kind) {
    return static_cast<int>(kind) - static_cast<int>(Kind::Helmet);
}

Item describe(JNIEnv* env, jobject stack) {
    player::StackInfo info;

    if(!stack || !player::stack_info(env, stack, info)) {
        return {};
    }

    Item item = tiered(info.id);
    item.count = info.count;

    if(!is_gear(item.kind)) {
        item.kind = plain_kind(info.id);

        return item;
    }

    float wear = info.max_damage > 0 ? 1.0f - static_cast<float>(info.damage) / info.max_damage : 1.0f;
    item.score += bonus(env, stack, bonuses_for(item.kind)) + wear * kWear;

    return item;
}

bool placeable(JNIEnv* env, jobject stack, int& count) {
    player::StackInfo info;

    if(!stack || !player::stack_info(env, stack, info)) {
        return false;
    }

    count = info.count;
    bool falls = std::find(kFalling.begin(), kFalling.end(), info.id) != kFalling.end();

    return !falls && describe(env, stack).kind == Kind::Block;
}

int block_slot(JNIEnv* env, jobject self, int from) {
    for(int step = 1; step < player::kHotbarSize; step++) {
        int slot = (from + step) % player::kHotbarSize;
        int count = 0;
        jobject stack = player::hotbar_stack(env, self, slot);
        bool usable = placeable(env, stack, count);
        jni_util::drop(env, {stack});

        if(usable) {
            return slot;
        }
    }

    return -1;
}
}
