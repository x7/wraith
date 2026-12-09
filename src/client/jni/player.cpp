#include "player.h"
#include "../core/log.h"
#include "class_patch.h"
#include "game.h"
#include "jni_util.h"
#include "mc_mappings.h"

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

namespace wraith::player {
namespace {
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

const Names kBlockCoords[] = {
    {.mcp = "blockX", .srg = "field_72311_b", .cheatbreaker_1_7_10 = "IlIlIIlIlIlIlIlIlIIIIlIIl", .fabric_1_7_10 = "field_596", .vanilla_1_7_10 = "b"},
    {.mcp = "blockY", .srg = "field_72312_c", .cheatbreaker_1_7_10 = "IllllIIIIIlIlllllllllIIlI", .fabric_1_7_10 = "field_597", .vanilla_1_7_10 = "c"},
    {.mcp = "blockZ", .srg = "field_72309_d", .cheatbreaker_1_7_10 = "IlIlIIIIIlIIlIlllIlIIIIlI", .fabric_1_7_10 = "field_598", .vanilla_1_7_10 = "d"},
};

constexpr int kMainSize = 36;
constexpr int kArmorSize = 4;

enum Flag {
    Sneaking = 1,
    Sprinting = 3,
    FlagCount = 8
};

struct Found {
    jmethodID id = nullptr;
    std::string sig;
};

bool flags_resolved = false;
jmethodID flag_getters[FlagCount] = {};

bool state_resolved = false;
jfieldID on_ground_fid = nullptr;
jfieldID hurt_time_fid = nullptr;

bool inventory_resolved = false;
jfieldID inventory_fid = nullptr;
jfieldID main_fid = nullptr;
jfieldID current_fid = nullptr;
jfieldID item_fid = nullptr;

bool blocks_resolved = false;
jfieldID world_fid = nullptr;
jfieldID block_pos_fid = nullptr;
jfieldID coord_fids[3] = {};
Found get_block_state;
Found world_get_block;
Found state_get_block;

bool returns_game_object(const std::string& sig) {
    size_t close = sig.find(')');

    return close != std::string::npos && sig.compare(close, 2, ")L") == 0 && sig.compare(close, 7, ")Ljava/") != 0;
}

bool no_params(const std::string& sig) {
    return sig.rfind("()", 0) == 0;
}

bool game_type(const std::string& sig) {
    return sig[0] == 'L' && sig.rfind("Ljava/", 0) != 0;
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
    Found found;
    jni_util::walk_hierarchy(env, start, [&](jclass cls) {
        found = match_in(jni_util::jvmti(env), cls, candidates, params);

        return found.id != nullptr;
    });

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

int flag_index(const std::vector<class_patch::Instruction>& code) {
    bool getter = code.size() == 4 && code[0].op == 0x2A && code[1].op >= 0x03 && code[1].op <= 0x08 && code[2].op == 0xB6 &&
                  code[2].desc == "(I)Z" && code[3].op == 0xAC;

    return getter ? code[1].op - 0x03 : -1;
}

void resolve_flags(JNIEnv* env, jobject player) {
    flags_resolved = true;
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    jclass base = jni_util::base_class(env, player);

    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, base)) {
        bool candidate = method.sig == "()Z" && !(method.mods & jni_util::kNoBody);
        int index = candidate ? flag_index(class_patch::live_code(jvmti, base, method.id)) : -1;

        if(index >= 0 && !flag_getters[index]) {
            flag_getters[index] = method.id;
        }
    }

    env->DeleteLocalRef(base);
    wraith_log << "[Wraith] Player flags: sneak=" << (flag_getters[Sneaking] != nullptr) << " sprint=" << (flag_getters[Sprinting] != nullptr)
               << std::endl;
}

bool flag(JNIEnv* env, jobject player, Flag index) {
    if(!flags_resolved) {
        resolve_flags(env, player);
    }

    jboolean on = flag_getters[index] ? env->CallBooleanMethod(player, flag_getters[index]) : JNI_FALSE;

    return !jni_util::clear(env) && on;
}

void resolve_state(JNIEnv* env, jobject player) {
    state_resolved = true;
    McNames& names = McNames::instance();
    jclass cls = env->GetObjectClass(player);
    on_ground_fid = jni_util::field_id(env, cls, names.on_ground_field, "Z");
    hurt_time_fid = jni_util::field_id(env, cls, names.hurt_time_field, "I");
    env->DeleteLocalRef(cls);
}

jni_util::FieldInfo array_of_length(JNIEnv* env, jobject object, int length) {
    jclass cls = env->GetObjectClass(object);
    jni_util::FieldInfo found{};

    for(const jni_util::FieldInfo& field : jni_util::fields_of(jni_util::jvmti(env), cls)) {
        jobject value = !found.id && field.sig.rfind("[L", 0) == 0 ? env->GetObjectField(object, field.id) : nullptr;

        if(value && env->GetArrayLength(static_cast<jarray>(value)) == length) {
            found = field;
        }

        jni_util::drop(env, {value});
    }

    env->DeleteLocalRef(cls);

    return found;
}

jfieldID inventory_in(JNIEnv* env, jobject player, jclass cls) {
    for(const jni_util::FieldInfo& field : jni_util::fields_of(jni_util::jvmti(env), cls)) {
        jobject value = game_type(field.sig) ? env->GetObjectField(player, field.id) : nullptr;
        bool inventory = value && array_of_length(env, value, kMainSize).id && array_of_length(env, value, kArmorSize).id;
        jni_util::drop(env, {value});

        if(inventory) {
            return field.id;
        }
    }

    return nullptr;
}

bool takes_stack_first(JNIEnv* env, jclass cls, const std::string& stack) {
    std::string prefix = "(L" + stack + ";L";

    for(const jni_util::MethodInfo& method : jni_util::methods_of(jni_util::jvmti(env), cls)) {
        if(method.sig.rfind(prefix, 0) == 0 && method.sig.back() == 'F') {
            return true;
        }
    }

    return false;
}

jfieldID find_item_field(JNIEnv* env, jclass stack_class, const std::string& stack) {
    for(const jni_util::FieldInfo& field : jni_util::fields_of(jni_util::jvmti(env), stack_class)) {
        jclass type = game_type(field.sig) ? jni_util::load_class(env, stack_class, jni_util::strip_sig(field.sig.c_str())) : nullptr;
        bool item = type && takes_stack_first(env, type, stack);
        jni_util::drop(env, {type});

        if(item) {
            return field.id;
        }
    }

    return nullptr;
}

void resolve_inventory(JNIEnv* env, jobject player) {
    inventory_resolved = true;
    jclass cls = env->GetObjectClass(player);
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        inventory_fid = inventory_in(env, player, current);

        return inventory_fid != nullptr;
    });
    env->DeleteLocalRef(cls);
    jobject inventory = inventory_fid ? env->GetObjectField(player, inventory_fid) : nullptr;
    jclass inventory_class = inventory ? env->GetObjectClass(inventory) : nullptr;
    jni_util::FieldInfo main = inventory ? array_of_length(env, inventory, kMainSize) : jni_util::FieldInfo{};
    main_fid = main.id;
    current_fid = inventory_class ? field_of_type(env, inventory_class, "I") : nullptr;
    std::string stack = main.id ? jni_util::strip_sig(main.sig.substr(1).c_str()) : "";
    jclass stack_class = stack.empty() ? nullptr : jni_util::load_class(env, inventory_class, stack);
    item_fid = stack_class ? find_item_field(env, stack_class, stack) : nullptr;
    jni_util::clear(env);
    jni_util::drop(env, {stack_class, inventory_class, inventory});
    wraith_log << "[Wraith] Inventory: inventory=" << (inventory_fid != nullptr) << " main=" << (main_fid != nullptr)
               << " current=" << (current_fid != nullptr) << " item=" << (item_fid != nullptr) << std::endl;
}

jobject inventory_of(JNIEnv* env, jobject player) {
    if(!inventory_resolved) {
        resolve_inventory(env, player);
    }

    return inventory_fid && current_fid ? env->GetObjectField(player, inventory_fid) : nullptr;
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

void resolve_blocks(JNIEnv* env, jobject mouse_over) {
    blocks_resolved = true;
    jobject minecraft = Game::instance().minecraft();
    jclass minecraft_class = env->GetObjectClass(minecraft);
    jclass hit_class = env->GetObjectClass(mouse_over);
    world_fid = find_field(env, minecraft_class, kTheWorld, "");
    jobject world = world_fid ? env->GetObjectField(minecraft, world_fid) : nullptr;
    jclass world_class = world ? env->GetObjectClass(world) : nullptr;
    get_block_state = world_class ? find_method(env, world_class, kGetBlockState, jni_util::one_object_param) : Found{};

    if(get_block_state.id) {
        block_pos_fid = field_of_type(env, hit_class, get_block_state.sig.substr(1, get_block_state.sig.find(')') - 1));
    }

    if(!get_block_state.id && world_class) {
        world_get_block = find_method(env, world_class, kWorldGetBlock, [](const std::string& sig) {
            return sig.rfind("(III)", 0) == 0;
        });
        resolve_coords(env, hit_class);
    }

    jni_util::drop(env, {world_class, world, hit_class, minecraft_class});
}

jobject block_from_state(JNIEnv* env, jobject world, jobject mouse_over) {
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
}

bool sprinting(JNIEnv* env, jobject player) {
    return flag(env, player, Sprinting);
}

bool sneaking(JNIEnv* env, jobject player) {
    return flag(env, player, Sneaking);
}

bool on_ground(JNIEnv* env, jobject player) {
    if(!state_resolved) {
        resolve_state(env, player);
    }

    return on_ground_fid && env->GetBooleanField(player, on_ground_fid);
}

int hurt_time(JNIEnv* env, jobject player) {
    if(!state_resolved) {
        resolve_state(env, player);
    }

    return hurt_time_fid ? env->GetIntField(player, hurt_time_fid) : 0;
}

int held_slot(JNIEnv* env, jobject player) {
    jobject inventory = inventory_of(env, player);
    int slot = inventory ? env->GetIntField(inventory, current_fid) : -1;
    jni_util::drop(env, {inventory});

    return slot;
}

void select_slot(JNIEnv* env, jobject player, int slot) {
    jobject inventory = slot >= 0 && slot < kHotbarSize ? inventory_of(env, player) : nullptr;

    if(inventory) {
        env->SetIntField(inventory, current_fid, slot);
    }

    jni_util::drop(env, {inventory});
}

jobject hotbar_stack(JNIEnv* env, jobject player, int slot) {
    jobject inventory = slot >= 0 && slot < kHotbarSize ? inventory_of(env, player) : nullptr;
    jobject main = inventory && main_fid ? env->GetObjectField(inventory, main_fid) : nullptr;
    jobject stack = main ? env->GetObjectArrayElement(static_cast<jobjectArray>(main), slot) : nullptr;
    jni_util::drop(env, {main, inventory});

    return jni_util::clear(env) ? nullptr : stack;
}

jobject item_of(JNIEnv* env, jobject stack) {
    return stack && item_fid ? env->GetObjectField(stack, item_fid) : nullptr;
}

jobject block_under(JNIEnv* env, jobject mouse_over) {
    if(!blocks_resolved) {
        resolve_blocks(env, mouse_over);
    }

    jobject world = world_fid ? env->GetObjectField(Game::instance().minecraft(), world_fid) : nullptr;
    bool by_state = world && get_block_state.id && block_pos_fid;
    bool by_coords = world && world_get_block.id && coord_fids[2];
    jobject block = by_state ? block_from_state(env, world, mouse_over) : nullptr;

    if(by_coords) {
        jint x = env->GetIntField(mouse_over, coord_fids[0]);
        jint y = env->GetIntField(mouse_over, coord_fids[1]);
        jint z = env->GetIntField(mouse_over, coord_fids[2]);
        block = env->CallObjectMethod(world, world_get_block.id, x, y, z);
    }

    jni_util::drop(env, {world});

    return jni_util::clear(env) ? nullptr : block;
}
}
