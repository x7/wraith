#include "player.h"
#include "../core/log.h"
#include "class_patch.h"
#include "game.h"
#include "jni_util.h"
#include "mc_mappings.h"
#include "world_render.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace wraith::player {
namespace {
const Names kThirdPerson = {
    .mcp = "thirdPersonView",
    .srg = "field_74320_O",
    .oneclient = "f_33865429",
    .cheatbreaker_1_7_10 = "IlllIlIllllIIIIIIIlIlIllI",
    .cheatbreaker_1_8_9 = "IlIlIllllIIllIllIIIlIIIll",
    .fabric_1_7_10 = "field_949",
    .fabric_1_8_9 = "field_949",
    .vanilla_1_7_10 = "aw",
    .vanilla_1_8_9 = "aB",
};

constexpr int kStandPoses = 6;

const Names kLoadedEntities = {
    .mcp = "loadedEntityList",
    .srg = "field_72996_f",
    .oneclient = "f_97717459",
    .cheatbreaker_1_7_10 = "IllIIlllllllIIllIIIIIIIlI",
    .cheatbreaker_1_8_9 = "IlIlIlIIlIIIlllIlIlIIIIII",
    .laby_1_7_10 = "field_9229",
    .fabric_1_7_10 = "field_4541",
    .fabric_1_8_9 = "field_4541",
    .vanilla_1_7_10 = "e",
    .vanilla_1_8_9 = "f",
};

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
constexpr jint kProbeCount = 37;
constexpr jint kProbeDamage = 23;
constexpr unsigned char kBipush = 0x10;
constexpr unsigned char kIload1 = 0x1B;
constexpr int kArmorSize = 4;

enum Flag {
    Sneaking = 1,
    Sprinting = 3,
    Invisible = 5,
    FlagCount = 8
};

struct Found {
    jmethodID id = nullptr;
    std::string sig;
};

bool sight_resolved = false;
jmethodID sight_mid = nullptr;

bool flags_resolved = false;
jmethodID flag_getters[FlagCount] = {};

bool state_resolved = false;
jfieldID on_ground_fid = nullptr;
jfieldID against_wall_fid = nullptr;
jfieldID hurt_time_fid = nullptr;
bool types_learned = false;
jclass living_class = nullptr;
jclass player_class = nullptr;
jclass mob_type = nullptr;
std::vector<std::pair<jclass, Kind>> known_kinds;
bool health_resolved = false;
jmethodID health_mid = nullptr;
jmethodID max_health_mid = nullptr;
bool equipment_resolved = false;
jmethodID equipment_mid = nullptr;
bool stack_resolved = false;
jfieldID count_fid = nullptr;
jfieldID damage_fid = nullptr;
jfieldID max_damage_fid = nullptr;
bool angles_resolved = false;
Rotations rotation_info;
bool reported_resolved = false;
jfieldID reported_fids[2] = {};
jfieldID view_fid = nullptr;
bool view_resolved = false;
bool item_id_resolved = false;
jclass item_class = nullptr;
jmethodID item_id_mid = nullptr;

bool motion_resolved = false;
jfieldID motion_fids[2] = {};

bool team_resolved = false;
jmethodID team_mid = nullptr;
jmethodID plain_name_mid = nullptr;
jclass team_format_class = nullptr;
jmethodID team_format_mid = nullptr;

bool use_resolved = false;
jfieldID use_count_fid = nullptr;
jfieldID in_use_fid = nullptr;
bool entities_resolved = false;
jfieldID entities_fid = nullptr;
jmethodID to_array = nullptr;
jobject frame_world = nullptr;
jobjectArray frame_entities = nullptr;
bool frames_tracked = false;
bool bounds_resolved = false;
jfieldID box_fid = nullptr;
jfieldID box_fids[6] = {};

bool inventory_resolved = false;
std::string stack_sig;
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
               << " invis=" << (flag_getters[Invisible] != nullptr) << std::endl;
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
    against_wall_fid = jni_util::field_id(env, cls, names.against_wall_field, "Z");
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
    current_fid = inventory_class ? jni_util::field_of_type(env, inventory_class, "I") : nullptr;
    std::string stack = main.id ? jni_util::strip_sig(main.sig.substr(1).c_str()) : "";
    stack_sig = "L" + stack + ";";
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
    std::vector<jfieldID> ints = jni_util::fields_of_type(env, hit_class, "I");

    for(int i = 0; i < 3; i++) {
        jfieldID named = find_field(env, hit_class, kBlockCoords[i], "I");
        coord_fids[i] = named ? named : (ints.size() >= 3 ? ints[i] : nullptr);
    }
}

jmethodID id_getter(JNIEnv* env, jclass cls) {
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    std::string sig = "(L" + jni_util::class_name(jvmti, cls) + ";)I";

    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, cls)) {
        if((method.mods & 0x0008) && method.sig == sig) {
            return method.id;
        }
    }

    return nullptr;
}

void resolve_item_id(JNIEnv* env, jobject item) {
    item_id_resolved = true;
    jclass cls = env->GetObjectClass(item);
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        item_id_mid = id_getter(env, current);
        item_class = item_id_mid ? static_cast<jclass>(env->NewGlobalRef(current)) : nullptr;

        return item_id_mid != nullptr;
    });
    env->DeleteLocalRef(cls);
}

std::vector<std::string> float_reads(const std::vector<class_patch::Instruction>& code, const std::string& owner) {
    std::vector<std::string> names;

    for(const class_patch::Instruction& ins : code) {
        bool own = ins.op == 0xB4 && ins.desc == "F" && ins.owner == owner;
        bool fresh = own && std::find(names.begin(), names.end(), ins.name) == names.end();

        if(fresh) {
            names.push_back(ins.name);
        }
    }

    return names;
}

bool learn_rotations(const std::vector<class_patch::Instruction>& code, const std::string& owner) {
    int turn_steps = 0;

    for(const class_patch::Instruction& ins : code) {
        turn_steps += ins.op == 0x14 && ins.number == 0.15 ? 1 : 0;
    }

    std::vector<std::string> names = float_reads(code, owner);

    if(turn_steps != 2 || names.size() != RotationCount) {
        return false;
    }

    std::copy(names.begin(), names.end(), rotation_info.names);

    return true;
}

std::string reported_partner(const std::vector<class_patch::Instruction>& code, const std::string& angle, const std::string& owner) {
    for(size_t idx = 0; idx + 3 < code.size(); idx++) {
        bool reads = code[idx].op == 0xB4 && code[idx].name == angle && code[idx].desc == "F";
        bool diff = code[idx + 1].op == 0x2A && code[idx + 2].op == 0xB4 && code[idx + 2].desc == "F" && code[idx + 2].owner == owner;

        if(reads && diff && code[idx + 3].op == 0x66 && code[idx + 3].next == 0x8D) {
            return code[idx + 2].name;
        }
    }

    return "";
}

bool learn_reported(JNIEnv* env, jvmtiEnv* jvmti, jclass cls) {
    std::string owner = jni_util::class_name(jvmti, cls);

    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, cls)) {
        std::vector<class_patch::Instruction> code = method.mods & jni_util::kNoBody ? std::vector<class_patch::Instruction>() : class_patch::live_code(jvmti, cls, method.id);
        std::string pitch = reported_partner(code, rotation_info.names[Pitch], owner);
        std::string yaw = reported_partner(code, rotation_info.names[Yaw], owner);

        if(!pitch.empty() && !yaw.empty()) {
            reported_fids[Pitch] = env->GetFieldID(cls, pitch.c_str(), "F");
            reported_fids[Yaw] = env->GetFieldID(cls, yaw.c_str(), "F");

            return !jni_util::clear(env) && reported_fids[Pitch] && reported_fids[Yaw];
        }
    }

    return false;
}

void resolve_reported(JNIEnv* env, jobject player) {
    reported_resolved = true;
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    jclass start = env->GetObjectClass(player);
    bool found = false;

    jni_util::walk_hierarchy(env, start, [&](jclass cls) {
        found = learn_reported(env, jvmti, cls);

        return found;
    });

    reported_fids[Yaw] = found ? reported_fids[Yaw] : nullptr;
    env->DeleteLocalRef(start);
    wraith_log << "[Wraith] Reported rotation: ok=" << found << std::endl;
}

void resolve_angles(JNIEnv* env, jobject entity) {
    angles_resolved = true;
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    jclass base = jni_util::base_class(env, entity);
    std::string owner = jni_util::class_name(jvmti, base);
    int matches = 0;

    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, base)) {
        bool candidate = method.sig == "(FF)V" && !(method.mods & jni_util::kNoBody);

        if(candidate && learn_rotations(class_patch::live_code(jvmti, base, method.id), owner)) {
            rotation_info.method = method.name;
            matches++;
        }
    }

    for(int i = 0; i < RotationCount && matches == 1; i++) {
        rotation_info.fids[i] = env->GetFieldID(base, rotation_info.names[i].c_str(), "F");
    }

    if(matches != 1 || jni_util::clear(env)) {
        rotation_info.fids[PrevYaw] = nullptr;
    }

    env->DeleteLocalRef(base);
}

jfieldID find_view_field(JNIEnv* env, jclass settings_class) {
    std::vector<jni_util::FieldInfo> fields = jni_util::fields_of(jni_util::jvmti(env), settings_class);
    std::vector<const char*> names = name_candidates(kThirdPerson);
    size_t file_pos = fields.size();

    for(size_t i = 0; i < fields.size(); i++) {
        bool named = std::find(names.begin(), names.end(), fields[i].name) != names.end();

        if(named && fields[i].sig == "I") {
            return fields[i].id;
        }

        if(fields[i].sig == "Ljava/io/File;" && file_pos == fields.size()) {
            file_pos = i;
        }
    }

    for(size_t i = file_pos + 2; i + 1 < fields.size(); i++) {
        if(fields[i].sig == "I" && fields[i - 1].sig == "Z" && fields[i + 1].sig == "Z") {
            return fields[i].id;
        }
    }

    return nullptr;
}

jfieldID use_count_in(JNIEnv* env, jclass cls, const std::vector<class_patch::Instruction>& code) {
    auto stack = std::find_if(code.begin(), code.end(), [](const class_patch::Instruction& ins) {
        return ins.op == 0xB5 && ins.desc == stack_sig;
    });
    auto count = std::find_if(code.begin(), code.end(), [](const class_patch::Instruction& ins) {
        return ins.op == 0xB5 && ins.desc == "I" && ins.prev == 0x1C;
    });

    if(stack == code.end() || count == code.end()) {
        return nullptr;
    }

    in_use_fid = jni_util::field_id(env, cls, stack->name.c_str(), stack_sig.c_str());

    return jni_util::field_id(env, cls, count->name.c_str(), "I");
}

jfieldID use_count_field(JNIEnv* env, jclass cls) {
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    std::string sig = "(" + stack_sig + "I)V";
    jfieldID found = nullptr;

    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, cls)) {
        bool shaped = !found && method.sig == sig && !(method.mods & jni_util::kNoBody);
        found = shaped ? use_count_in(env, cls, class_patch::live_code(jvmti, cls, method.id)) : found;
    }

    return found;
}

void resolve_use_count(JNIEnv* env, jobject player) {
    use_resolved = true;

    if(!inventory_resolved) {
        resolve_inventory(env, player);
    }

    jclass cls = env->GetObjectClass(player);
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        use_count_fid = use_count_field(env, current);

        return use_count_fid != nullptr;
    });
    env->DeleteLocalRef(cls);
}

void forget_frame_entities(JNIEnv* env) {
    jni_util::drop_global(env, {frame_world, frame_entities});
    frame_world = nullptr;
    frame_entities = nullptr;
}

void resolve_entities(JNIEnv* env, jobject world) {
    entities_resolved = true;
    jclass base = jni_util::base_class(env, world);
    jclass list = env->FindClass("java/util/List");
    entities_fid = find_field(env, base, kLoadedEntities, "Ljava/util/List;");
    to_array = list ? env->GetMethodID(list, "toArray", "()[Ljava/lang/Object;") : nullptr;
    jni_util::clear(env);
    jni_util::drop(env, {list, base});
}

bool box_shaped(JNIEnv* env, jclass cls) {
    return jni_util::fields_of_type(env, cls, "D").size() == 6 && jni_util::map_doubles(env, cls, box_fids, 6);
}

void resolve_bounds(JNIEnv* env, jobject entity) {
    bounds_resolved = true;
    jclass base = jni_util::base_class(env, entity);

    for(const jni_util::FieldInfo& field : jni_util::fields_of(jni_util::jvmti(env), base)) {
        jclass type = !box_fid && game_type(field.sig) ? jni_util::load_class(env, base, jni_util::strip_sig(field.sig.c_str())) : nullptr;
        box_fid = type && box_shaped(env, type) ? field.id : box_fid;
        jni_util::drop(env, {type});
    }

    jni_util::clear(env);
    env->DeleteLocalRef(base);
}

bool empty_marker(jvmtiEnv* jvmti, jclass cls) {
    return jni_util::methods_of(jvmti, cls).empty() && jni_util::fields_of(jvmti, cls, false).empty();
}

bool mob_shaped(JNIEnv* env, jclass iface) {
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    jint count = 0;
    jclass* parents = nullptr;

    if(jvmti->GetImplementedInterfaces(iface, &count, &parents) != JVMTI_ERROR_NONE) {
        return false;
    }

    bool shaped = count == 1 && empty_marker(jvmti, parents[0]) && !jni_util::fields_of(jvmti, iface, false).empty();

    for(jint i = 0; i < count; i++) {
        env->DeleteLocalRef(parents[i]);
    }

    jni_util::jfree(jvmti, parents);

    return shaped;
}

jclass mob_interface_of(JNIEnv* env, jclass cls) {
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    jint count = 0;
    jclass* interfaces = nullptr;
    jclass found = nullptr;

    if(jvmti->GetImplementedInterfaces(cls, &count, &interfaces) != JVMTI_ERROR_NONE) {
        return nullptr;
    }

    for(jint i = 0; i < count; i++) {
        if(!found && mob_shaped(env, interfaces[i])) {
            found = static_cast<jclass>(env->NewGlobalRef(interfaces[i]));
        }

        env->DeleteLocalRef(interfaces[i]);
    }

    jni_util::jfree(jvmti, interfaces);

    return found;
}

void learn_mob_type(JNIEnv* env, jclass cls) {
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        mob_type = mob_interface_of(env, current);

        return mob_type != nullptr;
    });
}

bool stand_shaped(JNIEnv* env, jclass cls) {
    std::map<std::string, int> counts;

    for(const jni_util::FieldInfo& field : jni_util::fields_of(jni_util::jvmti(env), cls)) {
        counts[field.sig] += game_type(field.sig) ? 1 : 0;
    }

    return std::any_of(counts.begin(), counts.end(), [](const auto& entry) {
        return entry.second >= kStandPoses;
    });
}

Kind classify(JNIEnv* env, jclass cls) {
    if(!env->IsAssignableFrom(cls, living_class)) {
        return Kind::Other;
    }

    if(player_class && env->IsAssignableFrom(cls, player_class)) {
        return Kind::Player;
    }

    if(stand_shaped(env, cls)) {
        return Kind::Other;
    }

    if(!mob_type) {
        learn_mob_type(env, cls);
    }

    return mob_type && env->IsAssignableFrom(cls, mob_type) ? Kind::Mob : Kind::Animal;
}

bool reads_health(const std::vector<class_patch::Instruction>& code) {
    int invokes = 0;
    bool watcher = false;
    bool slot = false;

    for(const class_patch::Instruction& ins : code) {
        invokes += ins.op >= 0xB6 && ins.op <= 0xB9 ? 1 : 0;
        watcher = watcher || (ins.op >= 0xB6 && ins.desc == "(I)F");
        slot = slot || ins.op == 0x10;
    }

    return invokes == 1 && watcher && slot;
}

bool reads_max_health(const std::vector<class_patch::Instruction>& code) {
    bool attribute = std::any_of(code.begin(), code.end(), [](const class_patch::Instruction& ins) {
        return ins.op == 0xB2;
    });
    bool narrows = std::any_of(code.begin(), code.end(), [](const class_patch::Instruction& ins) {
        return ins.op == 0x90;
    });

    return attribute && narrows;
}

void resolve_health(JNIEnv* env) {
    health_resolved = true;
    jvmtiEnv* jvmti = jni_util::jvmti(env);

    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, living_class)) {
        bool getter = method.sig == "()F" && !(method.mods & jni_util::kNoBody);
        std::vector<class_patch::Instruction> code = getter ? class_patch::live_code(jvmti, living_class, method.id) : std::vector<class_patch::Instruction>();
        health_mid = !health_mid && getter && reads_health(code) ? method.id : health_mid;
        max_health_mid = !max_health_mid && getter && reads_max_health(code) ? method.id : max_health_mid;
    }
}

bool armor_lookup(const std::vector<class_patch::Instruction>& code) {
    return std::any_of(code.begin(), code.end(), [](const class_patch::Instruction& ins) {
        return ins.op == 0x64;
    });
}

void resolve_equipment(JNIEnv* env) {
    equipment_resolved = true;
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    std::string sig = "(I)" + stack_sig;

    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, player_class)) {
        bool shaped = !equipment_mid && method.sig == sig && !(method.mods & jni_util::kNoBody);

        if(shaped && armor_lookup(class_patch::live_code(jvmti, player_class, method.id))) {
            equipment_mid = jni_util::method_id(env, living_class, method.name.c_str(), sig.c_str());
        }
    }
}

std::string int_put_after(const std::vector<class_patch::Instruction>& code, unsigned char prev) {
    auto put = std::find_if(code.begin(), code.end(), [&](const class_patch::Instruction& ins) {
        return ins.op == 0xB5 && ins.desc == "I" && ins.prev == prev;
    });

    return put != code.end() ? put->name : "";
}

jfieldID max_damage_field(JNIEnv* env, jclass item_base) {
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    std::string setter_sig = "(I)L" + jni_util::class_name(jvmti, item_base) + ";";
    std::string limit;
    std::vector<std::string> setters;

    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, item_base)) {
        bool ctor = method.name == "<init>" && method.sig == "()V";
        bool setter = method.sig == setter_sig && !(method.mods & jni_util::kNoBody);
        std::vector<class_patch::Instruction> code = ctor || setter ? class_patch::live_code(jvmti, item_base, method.id) : std::vector<class_patch::Instruction>();
        limit = ctor ? int_put_after(code, kBipush) : limit;
        setters.push_back(setter ? int_put_after(code, kIload1) : "");
    }

    auto found = std::find_if(setters.begin(), setters.end(), [&](const std::string& name) {
        return !name.empty() && !limit.empty() && name != limit;
    });

    return found != setters.end() ? jni_util::field_id(env, item_base, found->c_str(), "I") : nullptr;
}

void probe_stack(JNIEnv* env, jclass stack_class, jclass item_base, jobject item) {
    std::string sig = "(L" + jni_util::class_name(jni_util::jvmti(env), item_base) + ";II)V";
    jmethodID ctor = jni_util::method_id(env, stack_class, "<init>", sig.c_str());
    jobject probe = ctor ? env->NewObject(stack_class, ctor, item, kProbeCount, kProbeDamage) : nullptr;

    if(jni_util::clear(env) || !probe) {
        return;
    }

    for(const jni_util::FieldInfo& field : jni_util::fields_of(jni_util::jvmti(env), stack_class)) {
        jint value = field.sig == "I" ? env->GetIntField(probe, field.id) : 0;
        count_fid = value == kProbeCount ? field.id : count_fid;
        damage_fid = value == kProbeDamage ? field.id : damage_fid;
    }

    env->DeleteLocalRef(probe);
}

void resolve_stack(JNIEnv* env, jobject stack, jobject item) {
    stack_resolved = true;
    jclass stack_class = env->GetObjectClass(stack);
    jclass item_base = jni_util::base_class(env, item);
    std::vector<jfieldID> stack_ints = jni_util::fields_of_type(env, stack_class, "I");
    std::vector<jfieldID> item_ints = jni_util::fields_of_type(env, item_base, "I");
    count_fid = stack_ints.size() >= 3 ? stack_ints[0] : nullptr;
    damage_fid = stack_ints.size() >= 3 ? stack_ints[2] : nullptr;
    max_damage_fid = max_damage_field(env, item_base);
    max_damage_fid = max_damage_fid ? max_damage_fid : (item_ints.size() >= 2 ? item_ints[1] : nullptr);
    probe_stack(env, stack_class, item_base, item);
    jni_util::drop(env, {item_base, stack_class});
}

jclass chain_class(JNIEnv* env, jclass anchor, const std::vector<std::string>& chain, size_t from_top) {
    if(chain.size() <= from_top) {
        return nullptr;
    }

    jclass cls = jni_util::load_class(env, anchor, chain[chain.size() - 1 - from_top]);
    jclass global = cls ? static_cast<jclass>(env->NewGlobalRef(cls)) : nullptr;
    jni_util::drop(env, {cls});

    return global;
}

void learn_types(JNIEnv* env) {
    jobject self = Game::instance().local_player(env);

    if(!self) {
        return;
    }

    types_learned = true;
    jclass cls = env->GetObjectClass(self);
    std::vector<std::string> chain = jni_util::class_chain(env, cls);
    living_class = chain_class(env, cls, chain, 1);
    player_class = chain_class(env, cls, chain, 2);
    jni_util::drop(env, {cls, self});
}

void resolve_blocks(JNIEnv* env, jobject mouse_over) {
    blocks_resolved = true;
    jclass hit_class = env->GetObjectClass(mouse_over);
    jobject level = world(env);
    jclass world_class = level ? env->GetObjectClass(level) : nullptr;
    get_block_state = world_class ? find_method(env, world_class, kGetBlockState, jni_util::one_object_param) : Found{};

    if(get_block_state.id) {
        block_pos_fid = jni_util::field_of_type(env, hit_class, get_block_state.sig.substr(1, get_block_state.sig.find(')') - 1));
    }

    if(!get_block_state.id && world_class) {
        world_get_block = find_method(env, world_class, kWorldGetBlock, [](const std::string& sig) {
            return sig.rfind("(III)", 0) == 0;
        });
        resolve_coords(env, hit_class);
    }

    jni_util::drop(env, {world_class, level, hit_class});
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
bool formats_team(const std::vector<class_patch::Instruction>& code, size_t idx) {
    const class_patch::Instruction& team = code[idx];

    if(team.op != 0xB6 || team.desc.rfind("()L", 0) != 0 || idx + 3 >= code.size()) {
        return false;
    }

    std::string format = "(" + team.desc.substr(2) + "Ljava/lang/String;)Ljava/lang/String;";
    bool named = code[idx + 1].op == 0x2A && code[idx + 2].op == 0xB6 && code[idx + 2].desc == "()Ljava/lang/String;";

    return named && code[idx + 3].op == 0xB8 && code[idx + 3].desc == format;
}

size_t team_site(const std::vector<class_patch::Instruction>& code) {
    for(size_t idx = 0; idx < code.size(); idx++) {
        if(formats_team(code, idx)) {
            return idx;
        }
    }

    return code.size();
}

bool adopt_team(JNIEnv* env, jclass cls, const std::vector<class_patch::Instruction>& code, size_t idx) {
    jclass format = jni_util::load_class(env, cls, code[idx + 3].owner);
    jmethodID format_mid = format ? env->GetStaticMethodID(format, code[idx + 3].name.c_str(), code[idx + 3].desc.c_str()) : nullptr;
    format_mid = jni_util::clear(env) ? nullptr : format_mid;
    team_mid = jni_util::method_id(env, cls, code[idx].name.c_str(), code[idx].desc.c_str());
    plain_name_mid = jni_util::method_id(env, cls, code[idx + 2].name.c_str(), "()Ljava/lang/String;");
    team_format_class = format_mid ? static_cast<jclass>(env->NewGlobalRef(format)) : nullptr;
    team_format_mid = team_mid && plain_name_mid ? format_mid : nullptr;
    jni_util::drop(env, {format});

    return team_format_mid != nullptr;
}

bool learn_team_in(JNIEnv* env, jclass cls) {
    jvmtiEnv* jvmti = jni_util::jvmti(env);

    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, cls)) {
        bool getter = method.sig.rfind("()L", 0) == 0 && !(method.mods & jni_util::kNoBody);
        std::vector<class_patch::Instruction> code = getter ? class_patch::live_code(jvmti, cls, method.id) : std::vector<class_patch::Instruction>();
        size_t idx = team_site(code);

        if(idx < code.size()) {
            return adopt_team(env, cls, code, idx);
        }
    }

    return false;
}

void resolve_team(JNIEnv* env, jobject player) {
    team_resolved = true;
    jclass cls = env->GetObjectClass(player);
    bool found = false;
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        found = learn_team_in(env, current);

        return found;
    });
    env->DeleteLocalRef(cls);
    wraith_log << "[Wraith] Teams: name format " << (found ? "found" : "not found") << std::endl;
}

char colour_before(const std::string& text, size_t end) {
    const std::string mark = "\xC2\xA7";
    size_t pos = text.rfind(mark, end);

    while(pos != std::string::npos) {
        char code = pos + 2 < text.size() ? static_cast<char>(std::tolower(static_cast<unsigned char>(text[pos + 2]))) : 0;

        if(std::isxdigit(static_cast<unsigned char>(code))) {
            return code;
        }

        pos = pos == 0 ? std::string::npos : text.rfind(mark, pos - 1);
    }

    return 0;
}

bool resolve_motion(JNIEnv* env, jobject entity) {
    if(!motion_resolved) {
        McNames& names = McNames::instance();
        jclass cls = env->GetObjectClass(entity);
        motion_fids[0] = jni_util::field_id(env, cls, names.motion_x_field, "D");
        motion_fids[1] = jni_util::field_id(env, cls, names.motion_z_field, "D");
        motion_resolved = true;
        env->DeleteLocalRef(cls);
    }

    return motion_fids[0] && motion_fids[1];
}

bool traces_between(const std::string& desc) {
    size_t end = desc.find(';');

    if(desc.rfind("(L", 0) != 0 || end == std::string::npos) {
        return false;
    }

    std::string param = desc.substr(1, end);

    return desc.compare(1 + param.size(), param.size() + 2, param + ")L") == 0;
}

bool checks_sight(const std::vector<class_patch::Instruction>& code) {
    bool traces = std::any_of(code.begin(), code.end(), [](const class_patch::Instruction& ins) {
        return ins.op == 0xB6 && traces_between(ins.desc);
    });
    bool compares = std::any_of(code.begin(), code.end(), [](const class_patch::Instruction& ins) {
        return ins.op == 0xC6 || ins.op == 0xC7;
    });

    return traces && compares;
}

jmethodID find_sight(jvmtiEnv* jvmti, const std::string& sig) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, living_class)) {
        bool candidate = method.sig == sig && !(method.mods & (jni_util::kNoBody | jni_util::kStatic));

        if(candidate && checks_sight(class_patch::live_code(jvmti, living_class, method.id))) {
            return method.id;
        }
    }

    return nullptr;
}

void resolve_sight(JNIEnv* env, jobject entity) {
    sight_resolved = true;
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    jclass base = jni_util::base_class(env, entity);
    sight_mid = find_sight(jvmti, "(L" + jni_util::class_name(jvmti, base) + ";)Z");
    env->DeleteLocalRef(base);
    wraith_log << "[Wraith] Line of sight: " << (sight_mid != nullptr) << std::endl;
}
bool step_resolved = false;
jfieldID sensitivity_fid = nullptr;

bool near(double value, double want) {
    return std::fabs(value - want) < 0.0001;
}

size_t sensitivity_read(const std::vector<class_patch::Instruction>& code) {
    for(size_t idx = 0; idx + 4 < code.size(); idx++) {
        bool read = code[idx].op == 0xB4 && code[idx].desc == "F";
        bool scaled = (code[idx + 1].op == 0x12 || code[idx + 1].op == 0x13) && near(code[idx + 1].number, 0.6) && code[idx + 2].op == 0x6A;
        bool shifted = (code[idx + 3].op == 0x12 || code[idx + 3].op == 0x13) && near(code[idx + 3].number, 0.2) && code[idx + 4].op == 0x62;

        if(read && scaled && shifted) {
            return idx;
        }
    }

    return code.size();
}

bool reads_sensitivity(const std::vector<class_patch::Instruction>& code) {
    return sensitivity_read(code) < code.size();
}

bool frame_sig(const std::string& sig) {
    return sig.rfind("(F", 0) == 0 && sig.back() == 'V';
}

void resolve_step(JNIEnv* env, jobject options) {
    step_resolved = true;
    class_patch::FoundMethod found = class_patch::find_minecraft_method(env, jni_util::jvmti(env), frame_sig, reads_sensitivity);
    size_t at = found.cls ? sensitivity_read(found.code) : 0;
    jclass cls = found.cls ? env->GetObjectClass(options) : nullptr;
    sensitivity_fid = cls ? jni_util::field_id(env, cls, found.code[at].name.c_str(), "F") : nullptr;
    jni_util::clear(env);
    jni_util::drop(env, {cls, found.cls});
    wraith_log << "[Wraith] Mouse step: " << (sensitivity_fid != nullptr) << std::endl;
}
}

char team_colour(JNIEnv* env, jobject player) {
    if(!team_resolved) {
        resolve_team(env, player);
    }

    if(!team_format_mid) {
        return 0;
    }

    jobject team = env->CallObjectMethod(player, team_mid);
    jobject name = jni_util::clear(env) ? nullptr : env->CallObjectMethod(player, plain_name_mid);
    jobject text = jni_util::clear(env) ? nullptr : env->CallStaticObjectMethod(team_format_class, team_format_mid, team, name);
    std::string formatted = jni_util::clear(env) ? "" : jni_util::to_string(env, text);
    std::string plain = jni_util::to_string(env, name);
    jni_util::drop(env, {text, name, team});

    return colour_before(formatted, plain.empty() ? std::string::npos : formatted.find(plain));
}

std::string name(JNIEnv* env, jobject player) {
    if(!team_resolved) {
        resolve_team(env, player);
    }

    jobject text = plain_name_mid ? env->CallObjectMethod(player, plain_name_mid) : nullptr;
    std::string plain = jni_util::clear(env) ? "" : jni_util::to_string(env, text);
    jni_util::drop(env, {text});

    return plain;
}

bool horizontal_motion(JNIEnv* env, jobject entity, double out[2]) {
    if(!resolve_motion(env, entity)) {
        return false;
    }

    out[0] = env->GetDoubleField(entity, motion_fids[0]);
    out[1] = env->GetDoubleField(entity, motion_fids[1]);

    return true;
}

void set_horizontal_motion(JNIEnv* env, jobject entity, const double motion[2]) {
    if(resolve_motion(env, entity)) {
        env->SetDoubleField(entity, motion_fids[0], motion[0]);
        env->SetDoubleField(entity, motion_fids[1], motion[1]);
    }
}

bool same_team(JNIEnv* env, jobject player, jobject other) {
    char colour = team_colour(env, player);

    return colour != 0 && colour == team_colour(env, other);
}

bool invisible(JNIEnv* env, jobject entity) {
    return flag(env, entity, Invisible);
}

bool can_see(JNIEnv* env, jobject self, jobject entity) {
    if(!is_living(env, self)) {
        return true;
    }

    if(!sight_resolved) {
        resolve_sight(env, self);
    }

    jboolean seen = sight_mid ? env->CallBooleanMethod(self, sight_mid, entity) : JNI_TRUE;

    return jni_util::clear(env) || seen;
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

bool against_wall(JNIEnv* env, jobject player) {
    if(!state_resolved) {
        resolve_state(env, player);
    }

    return against_wall_fid && env->GetBooleanField(player, against_wall_fid);
}

int hurt_time(JNIEnv* env, jobject player) {
    if(!state_resolved) {
        resolve_state(env, player);
    }

    return hurt_time_fid ? env->GetIntField(player, hurt_time_fid) : 0;
}

int entity_id(JNIEnv* env, jobject entity) {
    static jmethodID hash_code = nullptr;

    if(!hash_code) {
        jclass object = env->FindClass("java/lang/Object");
        hash_code = env->GetMethodID(object, "hashCode", "()I");
        env->DeleteLocalRef(object);
    }

    return env->CallIntMethod(entity, hash_code);
}

bool is_living(JNIEnv* env, jobject entity) {
    if(!types_learned) {
        learn_types(env);
    }

    return entity && living_class && env->IsInstanceOf(entity, living_class);
}

bool kind_wanted(Kind kind, bool mobs, bool animals) {
    return kind == Kind::Player || (kind == Kind::Mob && mobs) || (kind == Kind::Animal && animals);
}

Kind kind_of(JNIEnv* env, jobject entity) {
    if(!is_living(env, entity)) {
        return Kind::Other;
    }

    jclass cls = env->GetObjectClass(entity);
    auto known = std::find_if(known_kinds.begin(), known_kinds.end(), [&](const std::pair<jclass, Kind>& entry) {
        return env->IsSameObject(entry.first, cls);
    });
    Kind kind = known != known_kinds.end() ? known->second : classify(env, cls);

    if(known == known_kinds.end()) {
        known_kinds.push_back({static_cast<jclass>(env->NewGlobalRef(cls)), kind});
    }

    env->DeleteLocalRef(cls);

    return kind;
}

bool health(JNIEnv* env, jobject entity, float& hp, float& max) {
    if(!is_living(env, entity)) {
        return false;
    }

    if(!health_resolved) {
        resolve_health(env);
    }

    hp = health_mid ? env->CallFloatMethod(entity, health_mid) : 0.0f;
    max = max_health_mid ? env->CallFloatMethod(entity, max_health_mid) : 0.0f;

    return !jni_util::clear(env) && health_mid;
}

jobject equipment(JNIEnv* env, jobject entity, int slot) {
    if(!is_living(env, entity)) {
        return nullptr;
    }

    if(!inventory_resolved) {
        jobject self = Game::instance().local_player(env);
        resolve_inventory(env, self);
        jni_util::drop(env, {self});
    }

    if(!equipment_resolved && player_class) {
        resolve_equipment(env);
    }

    jobject stack = equipment_mid ? env->CallObjectMethod(entity, equipment_mid, slot) : nullptr;

    return jni_util::clear(env) ? nullptr : stack;
}

bool stack_info(JNIEnv* env, jobject stack, StackInfo& info) {
    jobject item = item_of(env, stack);

    if(!item) {
        return false;
    }

    if(!stack_resolved) {
        resolve_stack(env, stack, item);
    }

    info.id = item_id(env, item);
    info.count = count_fid ? env->GetIntField(stack, count_fid) : 1;
    info.damage = damage_fid ? env->GetIntField(stack, damage_fid) : 0;
    info.max_damage = max_damage_fid ? env->GetIntField(item, max_damage_fid) : 0;
    env->DeleteLocalRef(item);

    return true;
}

jobject world(JNIEnv* env) {
    jobject minecraft = Game::instance().minecraft();

    if(!world_fid && minecraft) {
        jclass cls = env->GetObjectClass(minecraft);
        world_fid = find_field(env, cls, kTheWorld, "");
        env->DeleteLocalRef(cls);
    }

    return world_fid ? env->GetObjectField(minecraft, world_fid) : nullptr;
}

int item_id(JNIEnv* env, jobject item) {
    if(!item) {
        return -1;
    }

    if(!item_id_resolved) {
        resolve_item_id(env, item);
    }

    jint id = item_id_mid ? env->CallStaticIntMethod(item_class, item_id_mid, item) : -1;

    return jni_util::clear(env) ? -1 : id;
}

const Rotations* rotations(JNIEnv* env, jobject entity) {
    if(!angles_resolved) {
        resolve_angles(env, entity);
    }

    return rotation_info.fids[PrevYaw] ? &rotation_info : nullptr;
}

void sync_reported(JNIEnv* env, jobject player) {
    if(!reported_resolved && rotations(env, player)) {
        resolve_reported(env, player);
    }

    if(!reported_fids[Yaw]) {
        return;
    }

    env->SetFloatField(player, reported_fids[Yaw], env->GetFloatField(player, rotation_info.fids[Yaw]));
    env->SetFloatField(player, reported_fids[Pitch], env->GetFloatField(player, rotation_info.fids[Pitch]));
}

void stale_reported(JNIEnv* env, jobject player) {
    if(!reported_resolved && rotations(env, player)) {
        resolve_reported(env, player);
    }

    if(!reported_fids[Yaw]) {
        return;
    }

    float yaw = env->GetFloatField(player, rotation_info.fids[Yaw]);
    env->SetFloatField(player, reported_fids[Yaw], yaw - 180.0f);
}

bool view_angles(JNIEnv* env, jobject entity, float partial, float& yaw, float& pitch) {
    const Rotations* found = rotations(env, entity);

    if(!found) {
        return false;
    }

    jfieldID* fids = rotation_info.fids;
    float prev_yaw = env->GetFloatField(entity, fids[PrevYaw]);
    float prev_pitch = env->GetFloatField(entity, fids[PrevPitch]);
    yaw = prev_yaw + (env->GetFloatField(entity, fids[Yaw]) - prev_yaw) * partial;
    pitch = prev_pitch + (env->GetFloatField(entity, fids[Pitch]) - prev_pitch) * partial;

    return true;
}

jobject settings(JNIEnv* env) {
    McNames& names = McNames::instance();
    jobject minecraft = Game::instance().minecraft();
    jclass minecraft_class = env->GetObjectClass(minecraft);
    jfieldID fid = jni_util::field_id(env, minecraft_class, names.settings_field, names.settings_sig);
    env->DeleteLocalRef(minecraft_class);

    return fid ? env->GetObjectField(minecraft, fid) : nullptr;
}

int view_mode(JNIEnv* env) {
    jfieldID fid = view_field(env);
    jobject options = fid ? settings(env) : nullptr;
    int mode = options ? env->GetIntField(options, fid) : 0;
    jni_util::drop(env, {options});

    return mode;
}

int use_count(JNIEnv* env, jobject player) {
    if(!use_resolved) {
        resolve_use_count(env, player);
    }

    return use_count_fid ? env->GetIntField(player, use_count_fid) : 0;
}

bool clear_use(JNIEnv* env, jobject player) {
    if(!use_resolved) {
        resolve_use_count(env, player);
    }

    jobject stack = use_count_fid && in_use_fid ? env->GetObjectField(player, in_use_fid) : nullptr;

    if(!stack) {
        return false;
    }

    env->SetObjectField(player, in_use_fid, nullptr);
    env->SetIntField(player, use_count_fid, 0);
    env->DeleteLocalRef(stack);

    return true;
}

jobjectArray entities(JNIEnv* env, jobject world) {
    if(!entities_resolved) {
        resolve_entities(env, world);
    }

    frames_tracked = world_render::frame_start(env, forget_frame_entities);

    if(frame_entities && env->IsSameObject(frame_world, world)) {
        return static_cast<jobjectArray>(env->NewLocalRef(frame_entities));
    }

    jobject list = entities_fid && to_array ? env->GetObjectField(world, entities_fid) : nullptr;
    auto array = list ? static_cast<jobjectArray>(env->CallObjectMethod(list, to_array)) : nullptr;
    jni_util::drop(env, {list});
    array = jni_util::clear(env) ? nullptr : array;

    if(array && frames_tracked) {
        forget_frame_entities(env);
        frame_world = env->NewGlobalRef(world);
        frame_entities = static_cast<jobjectArray>(env->NewGlobalRef(array));
    }

    return array;
}

jobject box_of(JNIEnv* env, jobject entity) {
    if(!bounds_resolved) {
        resolve_bounds(env, entity);
    }

    return box_fid ? env->GetObjectField(entity, box_fid) : nullptr;
}

bool bounds(JNIEnv* env, jobject entity, double min[3], double max[3]) {
    jobject box = box_of(env, entity);

    if(!box) {
        return false;
    }

    for(int k = 0; k < 3; k++) {
        min[k] = env->GetDoubleField(box, box_fids[k]);
        max[k] = env->GetDoubleField(box, box_fids[k + 3]);
    }

    env->DeleteLocalRef(box);

    return true;
}

jfieldID view_field(JNIEnv* env) {
    if(view_resolved) {
        return view_fid;
    }

    view_resolved = true;
    jobject options = settings(env);
    jclass options_class = options ? env->GetObjectClass(options) : nullptr;
    view_fid = options_class ? find_view_field(env, options_class) : nullptr;
    jni_util::drop(env, {options_class, options});

    return view_fid;
}

float mouse_step(JNIEnv* env) {
    jobject options = settings(env);

    if(options && !step_resolved) {
        resolve_step(env, options);
    }

    float sens = options && sensitivity_fid ? env->GetFloatField(options, sensitivity_fid) : -1.0f;
    jni_util::drop(env, {options});

    if(sens < 0.0f) {
        return 0.0f;
    }

    float f = sens * 0.6f + 0.2f;

    return f * f * f * 8.0f * 0.15f;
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

int slot_item(JNIEnv* env, jobject player, int slot) {
    jobject stack = hotbar_stack(env, player, slot);
    jobject item = item_of(env, stack);
    int id = item_id(env, item);
    jni_util::drop(env, {item, stack});

    return id;
}

int held_item(JNIEnv* env, jobject player) {
    return slot_item(env, player, held_slot(env, player));
}

jobject block_under(JNIEnv* env, jobject mouse_over) {
    if(!blocks_resolved) {
        resolve_blocks(env, mouse_over);
    }

    jobject level = world(env);
    bool by_state = level && get_block_state.id && block_pos_fid;
    bool by_coords = level && world_get_block.id && coord_fids[2];
    jobject block = by_state ? block_from_state(env, level, mouse_over) : nullptr;

    if(by_coords) {
        jint x = env->GetIntField(mouse_over, coord_fids[0]);
        jint y = env->GetIntField(mouse_over, coord_fids[1]);
        jint z = env->GetIntField(mouse_over, coord_fids[2]);
        block = env->CallObjectMethod(level, world_get_block.id, x, y, z);
    }

    jni_util::drop(env, {level});

    return jni_util::clear(env) ? nullptr : block;
}
}
