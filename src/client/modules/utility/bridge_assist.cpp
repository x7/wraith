#include "../module.h"
#include "../../input/input.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "items.h"
#include "pacer.h"
#include "../movement/edge.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Bridge Assist";
    module.category = "Utility";
    module.description = "Sneaks for you at block edges while bridging";
    Setting offset = make_slider("Edge Offset", 0.05f, 0.0f, 0.2f, 0.01f);
    Setting delay = make_range("Sneak Delay", 50.0f, 100.0f, 0.0f, 400.0f, 10.0f);
    delay.suffix = "ms";
    module.settings.push_back(offset);
    module.settings.push_back(delay);
    module.settings.push_back(make_toggle("Auto Swap", true));
    module.settings.push_back(make_toggle("Holding Blocks", true));
    module.settings.push_back(make_toggle("Looking Down", true));
    module.settings.push_back(make_toggle("Sneak Key Pressed", false));
    module.settings.push_back(make_toggle("Moving Backwards", true));
    module.settings.push_back(make_toggle("Sneak In Air", false));
    module.update = update;

    return module;
}

RegisterModule registration(create);

constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
constexpr double kMinSpeed = 0.01;
constexpr double kReleaseReach = 0.25;
const std::vector<int> kFalling = {12, 13};

struct Held {
    int slot = -1;
    int count = 0;
    bool block = false;
};

edge::Sneak sneak;
Pacer release;
Pacer min_hold;
bool pending = false;
bool sneaking = false;
Held last;

bool bridge_block(JNIEnv* env, jobject stack, int& count) {
    player::StackInfo info;

    if(!stack || !player::stack_info(env, stack, info)) {
        return false;
    }

    count = info.count;
    bool falls = std::find(kFalling.begin(), kFalling.end(), info.id) != kFalling.end();

    return !falls && items::describe(env, stack).kind == items::Kind::Block;
}

Held held_now(JNIEnv* env, jobject self) {
    Held now;
    now.slot = player::held_slot(env, self);
    jobject stack = player::hotbar_stack(env, self, now.slot);
    now.block = bridge_block(env, stack, now.count);
    jni_util::drop(env, {stack});

    return now;
}

int next_block_slot(JNIEnv* env, jobject self, int from) {
    for(int step = 1; step < player::kHotbarSize; step++) {
        int slot = (from + step) % player::kHotbarSize;
        int count = 0;
        jobject stack = player::hotbar_stack(env, self, slot);
        bool usable = bridge_block(env, stack, count);
        jni_util::drop(env, {stack});

        if(usable) {
            return slot;
        }
    }

    return -1;
}

bool auto_swap(JNIEnv* env, jobject self, const Held& now) {
    bool ran_out = !now.block && last.block && now.slot == last.slot;
    int next = ran_out ? next_block_slot(env, self, now.slot) : -1;

    if(next >= 0) {
        player::select_slot(env, self, next);
    }

    return next >= 0;
}

bool backwards(JNIEnv* env) {
    Input& input = Input::instance();

    return input.held(env, "key.back") && !input.held(env, "key.forward");
}

bool wanted(JNIEnv* env, Module& module, jobject self, const Held& now) {
    if(module.setting("Holding Blocks")->bool_val && !now.block) {
        return false;
    }

    if(module.setting("Looking Down")->bool_val && !edge::looking_down(env, self)) {
        return false;
    }

    if(module.setting("Sneak Key Pressed")->bool_val && !Input::instance().held(env, "key.sneak")) {
        return false;
    }

    return !module.setting("Moving Backwards")->bool_val || backwards(env);
}

struct Travel {
    double dir[2];
    double speed;
};

Travel travel(JNIEnv* env, jobject self) {
    Travel ret{};
    double motion[2] = {};
    float yaw = 0.0f;
    float pitch = 0.0f;
    player::horizontal_motion(env, self, motion);
    ret.speed = std::sqrt(motion[0] * motion[0] + motion[1] * motion[1]);

    if(ret.speed > kMinSpeed) {
        ret.dir[0] = motion[0] / ret.speed;
        ret.dir[1] = motion[1] / ret.speed;

        return ret;
    }

    player::view_angles(env, self, 1.0f, yaw, pitch);
    ret.dir[0] = std::sin(yaw * kDegToRad);
    ret.dir[1] = -std::cos(yaw * kDegToRad);

    return ret;
}

bool open_ahead(JNIEnv* env, jobject self, const Travel& way, double reach) {
    jobject world = player::world(env);
    double dist = way.speed + reach;
    bool open = world && edge::open_below(env, self, world, way.dir[0] * dist, way.dir[1] * dist, edge::Probe::Footprint);
    jni_util::drop(env, {world});

    return open;
}

bool placed(const Held& now) {
    bool used_one = now.block && now.slot == last.slot && now.count < last.count;

    return used_one || (now.block && Input::instance().raw_mouse_clicked(1));
}

void stand_down() {
    pending = false;
    sneaking = false;
    last = Held();
}

void update(JNIEnv* env, Module& module, bool playing) {
    jobject self = module.enabled && playing ? Game::instance().local_player(env) : nullptr;
    Held now = self ? held_now(env, self) : Held();

    if(self && module.setting("Auto Swap")->bool_val && auto_swap(env, self, now)) {
        now = held_now(env, self);
    }

    if(!self || !wanted(env, module, self, now)) {
        jni_util::drop(env, {self});
        stand_down();
        sneak.hold(env, false, false);
        return;
    }

    Setting& delay = *module.setting("Sneak Delay");
    Travel way = travel(env, self);
    bool grounded = module.setting("Sneak In Air")->bool_val || player::on_ground(env, self);
    bool at_edge = grounded && open_ahead(env, self, way, module.setting("Edge Offset")->float_val);
    bool covered = !open_ahead(env, self, way, kReleaseReach);

    if(sneaking && placed(now)) {
        release.schedule(delay);
        pending = true;
    }

    if(at_edge && !sneaking) {
        min_hold.wait(static_cast<int>(delay.float_val));
    }

    pending = pending && !release.due();
    bool keep = sneaking && (!min_hold.due() || (grounded && !covered));
    sneaking = at_edge || pending || keep;
    last = now;
    jni_util::drop(env, {self});
    sneak.hold(env, sneaking, module.setting("Sneak Key Pressed")->bool_val);
}
}
}
