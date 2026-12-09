#include "../module.h"
#include "../../core/log.h"
#include "../../jni/class_patch.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/mc_mappings.h"

#include <algorithm>
#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Freelook";
    module.category = "Visuals";
    module.description = "Hold to look around without turning";
    module.hold_bind = true;
    module.update = update;

    return module;
}

RegisterModule registration(create);

enum Rotation {
    Pitch,
    Yaw,
    PrevPitch,
    PrevYaw,
    RotationCount
};

enum class State {
    Unknown,
    Ready,
    Unavailable
};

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

const char* kViewNatives[RotationCount] = {"pitch", "yaw", "prev_pitch", "prev_yaw"};
const char* kWrapNatives[RotationCount] = {"wrapped_pitch", "wrapped_yaw", "wrapped_prev_pitch", "wrapped_prev_yaw"};
const char* kViewSig = "(Ljava/lang/Object;)F";
const char* kWrapSig = "(Ljava/lang/Object;Ljava/lang/Object;Ljava/lang/Object;)F";
const std::string kOperationTail = ";Lcom/llamalad7/mixinextras/injector/wrapoperation/Operation;)F";

State state = State::Unknown;
jvmtiEnv* patcher = nullptr;
jclass entity = nullptr;
jclass renderer = nullptr;
jclass helper = nullptr;
jobject player_ref = nullptr;
std::string helper_name;
std::string set_angles;
std::string orient_name;
std::vector<std::string> player_chain;
std::string rotation_names[RotationCount];
jfieldID rotation_fids[RotationCount] = {};
jmethodID wrap_mids[RotationCount] = {};
jfieldID view_fid = nullptr;
bool looking = false;
float camera_yaw = 0.0f;
float camera_pitch = 0.0f;
jint saved_view = 0;

jboolean JNICALL native_turn(JNIEnv* env, jclass, jobject target, jfloat yaw, jfloat pitch) {
    if(!looking || !env->IsSameObject(target, player_ref)) {
        return JNI_FALSE;
    }

    camera_yaw += yaw * 0.15f;
    camera_pitch = std::clamp(camera_pitch - pitch * 0.15f, -90.0f, 90.0f);

    return JNI_TRUE;
}

bool freelooking(JNIEnv* env, jobject target) {
    return looking && env->IsSameObject(target, player_ref);
}

jfloat camera(Rotation rotation) {
    return rotation == Pitch || rotation == PrevPitch ? camera_pitch : camera_yaw;
}

jfloat view(JNIEnv* env, jobject target, Rotation rotation) {
    if(freelooking(env, target)) {
        return camera(rotation);
    }

    return env->GetFloatField(target, rotation_fids[rotation]);
}

jfloat wrapped_view(JNIEnv* env, jobject owner, jobject target, jobject operation, Rotation rotation) {
    if(freelooking(env, target)) {
        return camera(rotation);
    }

    return env->CallFloatMethod(owner, wrap_mids[rotation], target, operation);
}

jfloat JNICALL native_pitch(JNIEnv* env, jclass, jobject target) {
    return view(env, target, Pitch);
}

jfloat JNICALL native_yaw(JNIEnv* env, jclass, jobject target) {
    return view(env, target, Yaw);
}

jfloat JNICALL native_prev_pitch(JNIEnv* env, jclass, jobject target) {
    return view(env, target, PrevPitch);
}

jfloat JNICALL native_prev_yaw(JNIEnv* env, jclass, jobject target) {
    return view(env, target, PrevYaw);
}

jfloat JNICALL native_wrapped_pitch(JNIEnv* env, jclass, jobject owner, jobject target, jobject operation) {
    return wrapped_view(env, owner, target, operation, Pitch);
}

jfloat JNICALL native_wrapped_yaw(JNIEnv* env, jclass, jobject owner, jobject target, jobject operation) {
    return wrapped_view(env, owner, target, operation, Yaw);
}

jfloat JNICALL native_wrapped_prev_pitch(JNIEnv* env, jclass, jobject owner, jobject target, jobject operation) {
    return wrapped_view(env, owner, target, operation, PrevPitch);
}

jfloat JNICALL native_wrapped_prev_yaw(JNIEnv* env, jclass, jobject owner, jobject target, jobject operation) {
    return wrapped_view(env, owner, target, operation, PrevYaw);
}

bool player_type(const std::string& name) {
    return std::find(player_chain.begin(), player_chain.end(), name) != player_chain.end();
}

bool wrapped_read(const class_patch::Instruction& ins) {
    bool shaped = ins.op == 0xB6 && ins.desc.rfind("(L", 0) == 0 && ins.desc.size() > kOperationTail.size() + 2 &&
                  ins.desc.compare(ins.desc.size() - kOperationTail.size(), std::string::npos, kOperationTail) == 0;

    return shaped && player_type(ins.desc.substr(2, ins.desc.size() - kOperationTail.size() - 2));
}

bool reads_rotation(const class_patch::Instruction& ins, int rotation) {
    const std::string& name = rotation_names[rotation];

    if(wrapped_read(ins)) {
        return ins.name.size() > name.size() && ins.name.compare(ins.name.size() - name.size() - 1, std::string::npos, "$" + name) == 0;
    }

    return ins.op == 0xB4 && ins.desc == "F" && player_type(ins.owner) && ins.name == name;
}

int rotation_of(const class_patch::Instruction& ins) {
    for(int i = 0; i < RotationCount; i++) {
        if(reads_rotation(ins, i)) {
            return i;
        }
    }

    return -1;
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

    std::copy(names.begin(), names.end(), rotation_names);

    return true;
}

void learn_player_chain(JNIEnv* env, jobject player) {
    jclass cls = env->GetObjectClass(player);

    while(cls) {
        player_chain.push_back(jni_util::class_name(patcher, cls));
        jclass parent = env->GetSuperclass(cls);
        env->DeleteLocalRef(cls);
        cls = parent;
    }
}

bool find_set_angles(JNIEnv* env, jobject player) {
    learn_player_chain(env, player);
    jclass base = jni_util::base_class(env, player);
    std::string owner = jni_util::class_name(patcher, base);
    int matches = 0;

    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, base)) {
        bool candidate = method.sig == "(FF)V" && !(method.mods & jni_util::kNoBody);

        if(candidate && learn_rotations(class_patch::live_code(patcher, base, method.id), owner)) {
            set_angles = method.name;
            matches++;
        }
    }

    for(int i = 0; i < RotationCount && matches == 1; i++) {
        rotation_fids[i] = env->GetFieldID(base, rotation_names[i].c_str(), "F");
    }

    if(matches == 1 && !jni_util::clear(env) && rotation_fids[PrevYaw]) {
        entity = static_cast<jclass>(env->NewGlobalRef(base));
    }

    env->DeleteLocalRef(base);

    return entity != nullptr;
}

bool orients_camera(const std::vector<class_patch::Instruction>& code) {
    int reads = 0;

    for(const class_patch::Instruction& ins : code) {
        reads += rotation_of(ins) >= 0 ? 1 : 0;
    }

    return reads >= 12;
}

bool find_orient_camera(JNIEnv* env) {
    class_patch::FoundMethod found = class_patch::find_minecraft_method(env, patcher, "(F)V", orients_camera);

    if(!found.cls) {
        return false;
    }

    bool wraps_known = true;

    for(const class_patch::Instruction& ins : found.code) {
        int rotation = wrapped_read(ins) ? rotation_of(ins) : -1;

        if(rotation >= 0) {
            wrap_mids[rotation] = env->GetMethodID(found.cls, ins.name.c_str(), ins.desc.c_str());
            wraps_known = !jni_util::clear(env) && wrap_mids[rotation] && wraps_known;
        }
    }

    if(wraps_known) {
        renderer = static_cast<jclass>(env->NewGlobalRef(found.cls));
        orient_name = found.name;
    }

    env->DeleteLocalRef(found.cls);

    return renderer != nullptr;
}

bool define_helper(JNIEnv* env) {
    helper_name = jni_util::class_name(patcher, entity) + "$Freelook";
    jclass cls = jni_util::load_class(env, entity, helper_name);

    if(!cls) {
        class_patch::ClassWriter writer;
        uint16_t this_class = writer.class_ref(helper_name);
        uint16_t super_class = writer.class_ref("java/lang/Object");
        writer.add_native("turn", "(Ljava/lang/Object;FF)Z");

        for(int i = 0; i < RotationCount; i++) {
            writer.add_native(kViewNatives[i], kViewSig);
            writer.add_native(kWrapNatives[i], kWrapSig);
        }

        std::vector<uint8_t> bytes = writer.finish(this_class, super_class);
        jobject loader = jni_util::class_loader(env, entity);
        cls = env->DefineClass(helper_name.c_str(), loader, reinterpret_cast<const jbyte*>(bytes.data()), static_cast<jsize>(bytes.size()));
        cls = jni_util::clear(env) ? nullptr : cls;
        jni_util::drop(env, {loader});
    }

    if(!cls) {
        return false;
    }

    JNINativeMethod natives[] = {
        {const_cast<char*>("turn"), const_cast<char*>("(Ljava/lang/Object;FF)Z"), reinterpret_cast<void*>(native_turn)},
        {const_cast<char*>("pitch"), const_cast<char*>(kViewSig), reinterpret_cast<void*>(native_pitch)},
        {const_cast<char*>("yaw"), const_cast<char*>(kViewSig), reinterpret_cast<void*>(native_yaw)},
        {const_cast<char*>("prev_pitch"), const_cast<char*>(kViewSig), reinterpret_cast<void*>(native_prev_pitch)},
        {const_cast<char*>("prev_yaw"), const_cast<char*>(kViewSig), reinterpret_cast<void*>(native_prev_yaw)},
        {const_cast<char*>("wrapped_pitch"), const_cast<char*>(kWrapSig), reinterpret_cast<void*>(native_wrapped_pitch)},
        {const_cast<char*>("wrapped_yaw"), const_cast<char*>(kWrapSig), reinterpret_cast<void*>(native_wrapped_yaw)},
        {const_cast<char*>("wrapped_prev_pitch"), const_cast<char*>(kWrapSig), reinterpret_cast<void*>(native_wrapped_prev_pitch)},
        {const_cast<char*>("wrapped_prev_yaw"), const_cast<char*>(kWrapSig), reinterpret_cast<void*>(native_wrapped_prev_yaw)},
    };
    bool registered = env->RegisterNatives(cls, natives, static_cast<jint>(std::size(natives))) == JNI_OK && !jni_util::clear(env);

    if(registered) {
        helper = static_cast<jclass>(env->NewGlobalRef(cls));
    }

    env->DeleteLocalRef(cls);

    return helper != nullptr;
}

std::vector<unsigned char> patch_set_angles(const unsigned char* data, size_t length) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, set_angles, "(FF)V", info);

    if(!code_pos) {
        return {};
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t turn = pool.method_ref(pool.class_ref(helper_name), "turn", "(Ljava/lang/Object;FF)Z");
    std::vector<uint8_t> prefix = {
        0x2A,
        0x23,
        0x24,
        0xB8, static_cast<uint8_t>(turn >> 8), static_cast<uint8_t>(turn),
        0x99, 0x00, 0x04,
        0xB1,
    };

    return class_patch::insert_prefix(data, length, info, code_pos, pool, prefix, 3);
}

std::vector<unsigned char> patch_orient_camera(const unsigned char* data, size_t length) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, orient_name, "(F)V", info);

    if(!code_pos) {
        return {};
    }

    std::vector<class_patch::Instruction> code = class_patch::decode_method(data, info, code_pos);
    class_patch::ClassWriter pool(info.pool_count);
    uint16_t helper_ref = pool.class_ref(helper_name);
    uint16_t refs[RotationCount];
    uint16_t wrap_refs[RotationCount];

    for(int i = 0; i < RotationCount; i++) {
        refs[i] = pool.method_ref(helper_ref, kViewNatives[i], kViewSig);
        wrap_refs[i] = pool.method_ref(helper_ref, kWrapNatives[i], kWrapSig);
    }

    std::vector<unsigned char> result = pool.extend(data, length, info);
    size_t code_start = code_pos + 14 + pool.pool_size();

    for(const class_patch::Instruction& ins : code) {
        int rotation = rotation_of(ins);

        if(rotation >= 0) {
            class_patch::put_instruction(result, code_start + ins.pc, 0xB8, wrapped_read(ins) ? wrap_refs[rotation] : refs[rotation]);
        }
    }

    return result;
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(!redefined || !helper) {
        return;
    }

    if(env->IsSameObject(redefined, entity)) {
        class_patch::hand_back(jvmti, patch_set_angles(data, static_cast<size_t>(length)), new_length, new_data);
    }

    if(env->IsSameObject(redefined, renderer)) {
        class_patch::hand_back(jvmti, patch_orient_camera(data, static_cast<size_t>(length)), new_length, new_data);
    }
}

jfieldID find_view_field(JNIEnv* env, jclass settings_class) {
    std::vector<jni_util::FieldInfo> fields = jni_util::fields_of(patcher, settings_class);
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

jobject settings(JNIEnv* env) {
    McNames& names = McNames::instance();
    jobject minecraft = Game::instance().minecraft();
    jclass minecraft_class = env->GetObjectClass(minecraft);
    jfieldID fid = jni_util::field_id(env, minecraft_class, names.settings_field, names.settings_sig);
    env->DeleteLocalRef(minecraft_class);

    return fid ? env->GetObjectField(minecraft, fid) : nullptr;
}

bool ready(JNIEnv* env, jobject player) {
    if(state != State::Unknown) {
        return state == State::Ready;
    }

    state = State::Unavailable;
    patcher = class_patch::create(env, on_class_file);
    jobject options = patcher ? settings(env) : nullptr;
    jclass options_class = options ? env->GetObjectClass(options) : nullptr;
    view_fid = options_class ? find_view_field(env, options_class) : nullptr;
    jni_util::drop(env, {options_class, options});

    if(!view_fid || !find_set_angles(env, player) || !find_orient_camera(env) || !define_helper(env)) {
        wraith_log << "[Wraith] Freelook: camera code not found (view=" << (view_fid != nullptr) << " entity=" << (entity != nullptr)
                   << " renderer=" << (renderer != nullptr) << ")" << std::endl;

        return false;
    }

    bool ok = class_patch::retransform(env, patcher, entity) && class_patch::retransform(env, patcher, renderer);
    state = ok ? State::Ready : State::Unavailable;
    wraith_log << "[Wraith] Freelook: patched " << set_angles << " and " << orient_name << " ok=" << ok << std::endl;

    return ok;
}

void set_view(JNIEnv* env, jint view) {
    jobject options = settings(env);

    if(options) {
        env->SetIntField(options, view_fid, view);
    }

    jni_util::drop(env, {options});
}

void start(JNIEnv* env, jobject player) {
    if(player_ref) {
        env->DeleteGlobalRef(player_ref);
    }

    player_ref = env->NewGlobalRef(player);
    camera_yaw = env->GetFloatField(player, rotation_fids[Yaw]);
    camera_pitch = env->GetFloatField(player, rotation_fids[Pitch]);
    jobject options = settings(env);
    saved_view = options ? env->GetIntField(options, view_fid) : 0;
    jni_util::drop(env, {options});
    set_view(env, 1);
    looking = true;
}

void stop(JNIEnv* env) {
    looking = false;
    set_view(env, saved_view);
}

void update(JNIEnv* env, Module& module, bool) {
    jobject player = module.enabled ? Game::instance().local_player(env) : nullptr;
    bool want = player && ready(env, player);

    if(want && !looking) {
        start(env, player);
    }

    if(!want && looking) {
        stop(env);
    }

    jni_util::drop(env, {player});
}
}
}
