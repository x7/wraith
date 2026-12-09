#include "../module.h"
#include "../../input/input.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/mc_mappings.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Fast Place";
    module.category = "Utility";
    module.description = "Places blocks faster";
    module.settings.push_back(make_range("CPS", 12.0f, 16.0f, 5.0f, 20.0f));
    module.update = update;

    return module;
}

RegisterModule registration(create);

using Clock = std::chrono::steady_clock;

const Names kTheWorld = {
    .mcp = "theWorld",
    .srg = "field_71441_e",
    .oneclient = "f_26407825",
    .cheatbreaker_1_7_10 = "IlIIllIllIlllIIIlIlllllII",
    .cheatbreaker_1_8_9 = "IlIIlIlIllllIIIIIllIIIllI",
    .laby_1_7_10 = "field_1687",
    .fabric_1_7_10 = "field_3803",
    .fabric_1_8_9 = "field_3803",
    .vanilla_1_7_10 = "f",
    .vanilla_1_8_9 = "f",
};

const Names kGetBlockState = {
    .mcp = "getBlockState",
    .srg = "func_180495_p",
    .oneclient = "m_77852500",
    .cheatbreaker_1_8_9 = "IlIIlllllllllIlIlIlIIIlII",
    .fabric_1_8_9 = "p",
    .vanilla_1_8_9 = "p",
};

const Names kStateGetBlock = {
    .mcp = "getBlock",
    .srg = "func_177230_c",
    .oneclient = "m_41958956",
    .cheatbreaker_1_8_9 = "IlIIlllllllllIlIlIlIIIlII",
    .fabric_1_8_9 = "method_9028",
    .vanilla_1_8_9 = "c",
};

const Names kWorldGetBlock = {
    .mcp = "getBlock",
    .srg = "func_147439_a",
    .cheatbreaker_1_7_10 = "a_",
    .fabric_1_7_10 = "a",
    .vanilla_1_7_10 = "a",
};

const Names kGetHeldItem = {
    .mcp = "getHeldItem",
    .srg = "func_70694_bm",
    .oneclient = "m_68650840",
    .cheatbreaker_1_7_10 = "g_",
    .cheatbreaker_1_8_9 = "IlIlIIIIIIlIlllIIIlIllIII",
    .fabric_1_7_10 = "method_2640",
    .fabric_1_8_9 = "method_2640",
    .vanilla_1_7_10 = "be",
    .vanilla_1_8_9 = "bA",
};

const Names kGetItem = {
    .mcp = "getItem",
    .srg = "func_77973_b",
    .oneclient = "m_23235460",
    .cheatbreaker_1_7_10 = "IllllllIIIlIIlIllllIIIlll",
    .cheatbreaker_1_8_9 = "IlIlIllIIllIIIlllllllIllI",
    .fabric_1_7_10 = "method_3421",
    .fabric_1_8_9 = "method_3421",
    .vanilla_1_7_10 = "b",
    .vanilla_1_8_9 = "b",
};

const Names kBlockCoords[] = {
    {.mcp = "blockX", .srg = "field_72311_b", .cheatbreaker_1_7_10 = "IlIlIIlIlIlIlIlIlIIIIlIIl", .fabric_1_7_10 = "field_596", .vanilla_1_7_10 = "b"},
    {.mcp = "blockY", .srg = "field_72312_c", .cheatbreaker_1_7_10 = "IllllIIIIIlIlllllllllIIlI", .fabric_1_7_10 = "field_597", .vanilla_1_7_10 = "c"},
    {.mcp = "blockZ", .srg = "field_72309_d", .cheatbreaker_1_7_10 = "IlIlIIIIIlIIlIlllIlIIIIlI", .fabric_1_7_10 = "field_598", .vanilla_1_7_10 = "d"},
};

struct Found {
    jmethodID id = nullptr;
    std::string sig;
};

struct Hook {
    std::string base;
    std::string name;
    std::string sig;
};

bool resolved = false;
bool usable = false;
jfieldID delay_timer_fid = nullptr;
jfieldID world_fid = nullptr;
jfieldID block_pos_fid = nullptr;
jfieldID coord_fids[3] = {};
Found get_block_state;
Found world_get_block;
Found get_held_item;
Found state_get_block;
Found get_item;
Hook block_hook;
Hook item_hook;
std::map<std::string, bool> interactable_blocks;
std::map<std::string, bool> block_items;

bool clicking = false;
int next_delay = 0;
Clock::time_point last_click;

bool returns_game_object(const std::string& sig) {
    size_t close = sig.find(')');

    return close != std::string::npos && sig.compare(close, 2, ")L") == 0 && sig.compare(close, 7, ")Ljava/") != 0;
}

bool no_params(const std::string& sig) {
    return sig.rfind("()", 0) == 0;
}

bool one_object_param(const std::string& sig) {
    return sig.rfind("(L", 0) == 0 && sig.find(';') + 1 == sig.find(')');
}

Found match_in(jvmtiEnv* jvmti, jclass cls, const std::vector<const char*>& candidates, const std::function<bool(const std::string&)>& params) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, cls)) {
        bool named = std::find(candidates.begin(), candidates.end(), method.name) != candidates.end();
        bool shaped = !(method.mods & jni_util::kStatic) && returns_game_object(method.sig) && params(method.sig);

        if(named && shaped) {
            return {method.id, method.sig};
        }
    }

    return {};
}

Found find_method(JNIEnv* env, jclass start, const Names& names, const std::function<bool(const std::string&)>& params) {
    std::vector<const char*> candidates = name_candidates(names);
    jclass cls = static_cast<jclass>(env->NewLocalRef(start));
    Found found;

    while(cls && !found.id) {
        found = match_in(jni_util::jvmti(env), cls, candidates, params);
        jclass parent = env->GetSuperclass(cls);
        env->DeleteLocalRef(cls);
        cls = parent;
    }

    jni_util::drop(env, {cls});

    return found;
}

jfieldID find_field(JNIEnv* env, jclass cls, const Names& names, const std::string& sig) {
    std::vector<const char*> candidates = name_candidates(names);

    for(const jni_util::FieldInfo& field : jni_util::fields_of(jni_util::jvmti(env), cls)) {
        bool named = std::find(candidates.begin(), candidates.end(), field.name) != candidates.end();

        if(named && (sig.empty() ? field.sig[0] == 'L' : field.sig == sig)) {
            return field.id;
        }
    }

    return nullptr;
}

jfieldID field_of_type(JNIEnv* env, jclass cls, const std::string& sig) {
    for(const jni_util::FieldInfo& field : jni_util::fields_of(jni_util::jvmti(env), cls)) {
        if(field.sig == sig) {
            return field.id;
        }
    }

    return nullptr;
}

void resolve_coords(JNIEnv* env, jclass hit_class) {
    std::vector<jfieldID> ints;

    for(const jni_util::FieldInfo& field : jni_util::fields_of(jni_util::jvmti(env), hit_class)) {
        if(field.sig == "I") {
            ints.push_back(field.id);
        }
    }

    for(int i = 0; i < 3; i++) {
        jfieldID named = find_field(env, hit_class, kBlockCoords[i], "I");
        coord_fids[i] = named ? named : (ints.size() >= 3 ? ints[i] : nullptr);
    }
}

void resolve(JNIEnv* env, jobject player, jobject mouse_over) {
    resolved = true;
    jobject minecraft = Game::instance().minecraft();
    jclass minecraft_class = env->GetObjectClass(minecraft);
    jclass player_class = env->GetObjectClass(player);
    jclass hit_class = env->GetObjectClass(mouse_over);
    delay_timer_fid = jni_util::field_id(env, minecraft_class, McNames::instance().right_click_delay_field, "I");
    world_fid = find_field(env, minecraft_class, kTheWorld, "");
    get_held_item = find_method(env, player_class, kGetHeldItem, no_params);
    jobject world = world_fid ? env->GetObjectField(minecraft, world_fid) : nullptr;
    jclass world_class = world ? env->GetObjectClass(world) : nullptr;
    get_block_state = world_class ? find_method(env, world_class, kGetBlockState, one_object_param) : Found{};

    if(get_block_state.id) {
        block_pos_fid = field_of_type(env, hit_class, get_block_state.sig.substr(1, get_block_state.sig.find(')') - 1));
    }

    if(!get_block_state.id && world_class) {
        world_get_block = find_method(env, world_class, kWorldGetBlock, [](const std::string& sig) {
            return sig.rfind("(III)", 0) == 0;
        });
        resolve_coords(env, hit_class);
    }

    bool block_lookup = (get_block_state.id && block_pos_fid) || (world_get_block.id && coord_fids[2]);
    usable = delay_timer_fid && world_fid && get_held_item.id && block_lookup;
    jni_util::drop(env, {world_class, world, hit_class, player_class, minecraft_class});
}

jobject block_under(JNIEnv* env, jobject world, jobject mouse_over) {
    if(world_get_block.id) {
        jint x = env->GetIntField(mouse_over, coord_fids[0]);
        jint y = env->GetIntField(mouse_over, coord_fids[1]);
        jint z = env->GetIntField(mouse_over, coord_fids[2]);

        return env->CallObjectMethod(world, world_get_block.id, x, y, z);
    }

    jobject pos = env->GetObjectField(mouse_over, block_pos_fid);
    jobject state = pos ? env->CallObjectMethod(world, get_block_state.id, pos) : nullptr;
    jclass state_class = state && !state_get_block.id ? env->GetObjectClass(state) : nullptr;

    if(state_class) {
        state_get_block = find_method(env, state_class, kStateGetBlock, no_params);
    }

    jobject block = state && state_get_block.id ? env->CallObjectMethod(state, state_get_block.id) : nullptr;
    jni_util::drop(env, {state_class, state, pos});

    return block;
}

Hook learn_hook(JNIEnv* env, jobject object) {
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    jclass base = env->GetObjectClass(object);
    jclass parent = env->GetSuperclass(base);
    Hook hook;

    while(parent && jni_util::class_name(jvmti, parent) != "java/lang/Object") {
        env->DeleteLocalRef(base);
        base = parent;
        parent = env->GetSuperclass(base);
    }

    hook.base = jni_util::class_name(jvmti, base);

    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, base)) {
        bool forge_extra = method.name == "onItemUseFirst";
        bool on_use = !forge_extra && !(method.mods & jni_util::kStatic) && method.sig.size() > 5 && method.sig.compare(method.sig.size() - 5, 5, "FFF)Z") == 0;

        if(on_use) {
            hook.name = method.name;
            hook.sig = method.sig;
        }
    }

    jni_util::drop(env, {parent, base});

    return hook;
}

bool declares_method(jvmtiEnv* jvmti, jclass cls, const std::string& name, const std::string& sig) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, cls)) {
        if(method.name == name && method.sig == sig) {
            return true;
        }
    }

    return false;
}

bool overrides_hook(JNIEnv* env, jobject object, const Hook& hook) {
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    jclass cls = env->GetObjectClass(object);
    bool overrides = false;

    while(cls && !overrides && jni_util::class_name(jvmti, cls) != hook.base) {
        overrides = declares_method(jvmti, cls, hook.name, hook.sig);
        jclass parent = env->GetSuperclass(cls);
        env->DeleteLocalRef(cls);
        cls = parent;
    }

    jni_util::drop(env, {cls});

    return overrides;
}

bool has_block_field(JNIEnv* env, jobject item) {
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    std::string block_sig = "L" + block_hook.base + ";";
    jclass cls = env->GetObjectClass(item);
    bool found = false;

    while(cls && !found) {
        for(const jni_util::FieldInfo& field : jni_util::fields_of(jvmti, cls)) {
            found = found || field.sig == block_sig;
        }

        jclass parent = env->GetSuperclass(cls);
        env->DeleteLocalRef(cls);
        cls = parent;
    }

    jni_util::drop(env, {cls});

    return found;
}

bool cached_check(JNIEnv* env, jobject object, std::map<std::string, bool>& cache, bool (*check)(JNIEnv*, jobject)) {
    jclass cls = env->GetObjectClass(object);
    std::string name = jni_util::class_name(jni_util::jvmti(env), cls);
    env->DeleteLocalRef(cls);
    auto cached = cache.find(name);

    if(cached != cache.end()) {
        return cached->second;
    }

    bool result = check(env, object);
    cache[name] = result;

    return result;
}

bool is_interactable(JNIEnv* env, jobject block) {
    return block_hook.name.empty() || overrides_hook(env, block, block_hook);
}

bool is_block_item(JNIEnv* env, jobject item) {
    if(item_hook.base.empty()) {
        item_hook = learn_hook(env, item);
    }

    return !item_hook.name.empty() && overrides_hook(env, item, item_hook) && has_block_field(env, item);
}

bool holding_block(JNIEnv* env, jobject player) {
    jobject stack = env->CallObjectMethod(player, get_held_item.id);
    jclass stack_class = stack && !get_item.id ? env->GetObjectClass(stack) : nullptr;

    if(stack_class) {
        get_item = find_method(env, stack_class, kGetItem, no_params);
    }

    jobject item = stack && get_item.id ? env->CallObjectMethod(stack, get_item.id) : nullptr;
    bool places = item && cached_check(env, item, block_items, is_block_item);
    jni_util::drop(env, {item, stack_class, stack});

    return places;
}

bool can_fast_place(JNIEnv* env, jobject player) {
    Game& game = Game::instance();
    jobject mouse_over = game.mouse_over(env);

    if(!mouse_over || game.hit_of(env, mouse_over) != Hit::Block) {
        jni_util::drop(env, {mouse_over});

        return false;
    }

    if(!resolved) {
        resolve(env, player, mouse_over);
    }

    jobject world = usable ? env->GetObjectField(game.minecraft(), world_fid) : nullptr;
    jobject block = world ? block_under(env, world, mouse_over) : nullptr;

    if(block && block_hook.base.empty()) {
        block_hook = learn_hook(env, block);
    }

    bool allowed = block && !cached_check(env, block, interactable_blocks, is_interactable) && holding_block(env, player);
    jni_util::clear(env);
    jni_util::drop(env, {block, world, mouse_over});

    return allowed;
}

void update(JNIEnv* env, Module& module, bool playing) {
    Input& input = Input::instance();
    jobject use = input.keybind("key.use");
    bool mouse_down = input.raw_mouse_down(1);
    jobject player = module.enabled && playing && mouse_down && use ? Game::instance().local_player(env) : nullptr;
    bool should_place = player && input.can_click_keybinds() && can_fast_place(env, player);
    jni_util::drop(env, {player});

    if(clicking && !should_place && use) {
        input.set_keybind_down(env, use, mouse_down);
    }

    Clock::time_point now = Clock::now();

    if(should_place && !clicking) {
        next_delay = static_cast<int>(1000.0f / random_in_range(*module.setting("CPS")));
        last_click = now;
    }

    clicking = should_place;

    if(!clicking) {
        return;
    }

    jobject minecraft = Game::instance().minecraft();

    if(env->GetIntField(minecraft, delay_timer_fid) < 4) {
        env->SetIntField(minecraft, delay_timer_fid, 4);
    }

    auto since_last = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_click).count();

    if(since_last < next_delay) {
        return;
    }

    input.click_keybind(env, use);
    float base = 1000.0f / random_in_range(*module.setting("CPS"));
    last_click = now;
    next_delay = static_cast<int>(std::max(random_gaussian(base, base * 0.08f), 25.0f));
}
}
}
