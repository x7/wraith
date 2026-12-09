#include "../module.h"
#include "../../core/log.h"
#include "../../input/input.h"
#include "../../jni/class_patch.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"

#include <chrono>
#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Setting milliseconds(Setting setting, const std::string& visible_if) {
    setting.suffix = "ms";
    setting.visible_if = visible_if;

    return setting;
}

Module create() {
    Module module;
    module.name = "Auto Tool";
    module.category = "Utility";
    module.description = "Switches to the best tool for the block you're mining";
    module.settings.push_back(milliseconds(make_slider("Switch Delay", 0.0f, 0.0f, 1000.0f, 10.0f), ""));
    module.settings.push_back(make_toggle("Switch Back", true));
    module.settings.push_back(milliseconds(make_slider("Switch Back Delay", 0.0f, 0.0f, 1000.0f, 10.0f), "Switch Back"));
    module.settings.push_back(make_toggle("Sneak Only", false));
    module.update = update;

    return module;
}

RegisterModule registration(create);

using Clock = std::chrono::steady_clock;

constexpr jint kEfficiency = 32;
constexpr float kHarvestBonus = 100.0f;

bool resolved = false;
jmethodID dig_speed = nullptr;
jmethodID can_harvest = nullptr;
jclass enchant_helper = nullptr;
jmethodID enchant_level = nullptr;

bool mining = false;
bool going_back = false;
int original_slot = -1;
int chosen_slot = -1;
Clock::time_point mining_since;
Clock::time_point stopped_at;

long since(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
}

std::string find_dig_speed(JNIEnv* env, jclass stack_class) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(jni_util::jvmti(env), stack_class)) {
        bool shaped = !(method.mods & jni_util::kStatic) && jni_util::one_object_param(method.sig) && method.sig.back() == 'F';

        if(shaped) {
            dig_speed = method.id;

            return method.sig.substr(1, method.sig.find(')') - 1);
        }
    }

    return "";
}

void find_can_harvest(JNIEnv* env, jobject item, const std::string& block_sig) {
    jclass base = jni_util::base_class(env, item);

    for(const jni_util::MethodInfo& method : jni_util::methods_of(jni_util::jvmti(env), base)) {
        if(!(method.mods & jni_util::kStatic) && method.sig == "(" + block_sig + ")Z") {
            can_harvest = method.id;
        }
    }

    env->DeleteLocalRef(base);
}

class_patch::Instruction static_call(const std::vector<class_patch::Instruction>& code, const std::string& sig) {
    for(const class_patch::Instruction& ins : code) {
        if(ins.op == 0xB8 && ins.desc == sig) {
            return ins;
        }
    }

    return {};
}

class_patch::Instruction level_call(JNIEnv* env, jclass stack_class, const std::string& level_sig) {
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    class_patch::Instruction call;

    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, stack_class)) {
        call = call.owner.empty() ? static_call(class_patch::live_code(jvmti, stack_class, method.id), level_sig) : call;
    }

    return call;
}

void find_enchant_level(JNIEnv* env, jclass stack_class) {
    std::string level_sig = "(IL" + jni_util::class_name(jni_util::jvmti(env), stack_class) + ";)I";
    class_patch::Instruction call = level_call(env, stack_class, level_sig);
    jclass helper = call.owner.empty() ? nullptr : jni_util::load_class(env, stack_class, call.owner);
    enchant_level = helper ? env->GetStaticMethodID(helper, call.name.c_str(), level_sig.c_str()) : nullptr;

    if(!jni_util::clear(env) && enchant_level) {
        enchant_helper = static_cast<jclass>(env->NewGlobalRef(helper));
    }

    jni_util::drop(env, {helper});
}

void resolve(JNIEnv* env, jobject stack, jobject item) {
    resolved = true;
    jclass stack_class = env->GetObjectClass(stack);
    std::string block_sig = find_dig_speed(env, stack_class);

    if(!block_sig.empty()) {
        find_can_harvest(env, item, block_sig);
        find_enchant_level(env, stack_class);
    }

    env->DeleteLocalRef(stack_class);
    wraith_log << "[Wraith] Auto Tool: dig=" << (dig_speed != nullptr) << " harvest=" << (can_harvest != nullptr)
               << " efficiency=" << (enchant_level != nullptr) << std::endl;
}

float tool_score(JNIEnv* env, jobject stack, jobject item, jobject block) {
    jfloat speed = env->CallFloatMethod(stack, dig_speed, block);

    if(jni_util::clear(env) || speed <= 1.0f) {
        return 0.0f;
    }

    jboolean harvest = can_harvest ? env->CallBooleanMethod(item, can_harvest, block) : JNI_FALSE;
    jint efficiency = enchant_level ? env->CallStaticIntMethod(enchant_helper, enchant_level, kEfficiency, stack) : 0;
    jni_util::clear(env);
    float score = speed + (harvest ? kHarvestBonus : 0.0f);

    return efficiency > 0 ? score + static_cast<float>(efficiency * efficiency + 1) : score;
}

float slot_score(JNIEnv* env, jobject player, int slot, jobject block) {
    jobject stack = player::hotbar_stack(env, player, slot);
    jobject item = player::item_of(env, stack);

    if(item && !resolved) {
        resolve(env, stack, item);
    }

    float score = item && dig_speed ? tool_score(env, stack, item, block) : 0.0f;
    jni_util::drop(env, {item, stack});

    return score;
}

int better_tool(JNIEnv* env, jobject player, int held, jobject block) {
    float best = slot_score(env, player, held, block);
    int slot = -1;

    for(int i = 0; i < player::kHotbarSize; i++) {
        float score = i == held ? 0.0f : slot_score(env, player, i, block);

        if(score > best) {
            best = score;
            slot = i;
        }
    }

    return slot;
}

void forget() {
    going_back = false;
    original_slot = -1;
    chosen_slot = -1;
}

void switch_back(JNIEnv* env, jobject player) {
    if(chosen_slot >= 0 && player::held_slot(env, player) == chosen_slot) {
        player::select_slot(env, player, original_slot);
    }

    forget();
}

jobject mined_block(JNIEnv* env, jobject player, Module& module) {
    Game& game = Game::instance();
    Input& input = Input::instance();
    jobject attack = input.keybind("key.attack");
    bool attacking = attack && input.keybind_held(env, attack);
    bool sneak_ok = !module.setting("Sneak Only")->bool_val || player::sneaking(env, player);
    jobject mouse_over = attacking && sneak_ok ? game.mouse_over(env) : nullptr;
    jobject block = mouse_over && game.hit_of(env, mouse_over) == Hit::Block ? player::block_under(env, mouse_over) : nullptr;
    jni_util::drop(env, {mouse_over});

    return block;
}

void mine(JNIEnv* env, jobject player, Module& module, jobject block) {
    int held = player::held_slot(env, player);

    if(!mining) {
        mining_since = Clock::now();
    }

    mining = true;
    going_back = false;

    if(since(mining_since) < static_cast<long>(module.setting("Switch Delay")->float_val)) {
        return;
    }

    int best = better_tool(env, player, held, block);

    if(best < 0) {
        return;
    }

    original_slot = chosen_slot >= 0 ? original_slot : held;
    chosen_slot = best;
    player::select_slot(env, player, best);
}

void idle(JNIEnv* env, jobject player, Module& module) {
    bool back = module.setting("Switch Back")->bool_val;

    if(mining) {
        mining = false;
        stopped_at = Clock::now();
        going_back = back && chosen_slot >= 0;
    }

    if(!back) {
        forget();

        return;
    }

    if(going_back && since(stopped_at) >= static_cast<long>(module.setting("Switch Back Delay")->float_val)) {
        switch_back(env, player);
    }
}

void update(JNIEnv* env, Module& module, bool playing) {
    jobject player = playing ? Game::instance().local_player(env) : nullptr;

    if(!player) {
        mining = false;

        return;
    }

    if(!module.enabled) {
        mining = false;
        switch_back(env, player);
        env->DeleteLocalRef(player);

        return;
    }

    if(chosen_slot >= 0 && player::held_slot(env, player) != chosen_slot) {
        forget();
    }

    jobject block = mined_block(env, player, module);

    if(block) {
        mine(env, player, module, block);
    }

    if(!block) {
        idle(env, player, module);
    }

    jni_util::drop(env, {block, player});
}
}
}
