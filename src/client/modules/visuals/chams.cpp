#include "../module.h"
#include "../../core/log.h"
#include "../../jni/class_patch.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"

#include <dlfcn.h>
#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Chams";
    module.category = "Visuals";
    module.description = "See entities through walls";
    module.settings.push_back(make_toggle("Mobs", false));
    module.settings.push_back(make_toggle("Animals", false));
    module.update = update;

    return module;
}

RegisterModule registration(create);

enum class State {
    Unknown,
    Ready,
    Unavailable
};

#ifdef __APPLE__
const char* kGlLibrary = "/System/Library/Frameworks/OpenGL.framework/OpenGL";
#endif

#ifndef __APPLE__
const char* kGlLibrary = "libGL.so.1";
#endif

constexpr unsigned kDepthRange = 0x0B70;
constexpr double kChamsFar = 0.01;
constexpr unsigned kLightmapUnit = 0x84C1;
constexpr unsigned kActiveTexture = 0x84E0;
constexpr unsigned kCurrentTexCoords = 0x0B03;
constexpr float kFullBright = 240.0f;
const char* kRenderSig = "(Ljava/lang/Object;Ljava/lang/Object;DDDFF)V";
const char* kArgentum = "dev/rdh/argentum/impl/Argentum";
const char* kArgentumConfig = "Ldev/rdh/argentum/impl/config/ArgentumConfig;";
const char* kCuller = "dev/rdh/argentum/impl/render/terrain/ArgentumWorldRenderer";
const char* kVisibleSig = "(Ljava/lang/Object;)Z";
const char* kWrappedSig = "(Ljava/lang/Object;Ljava/lang/Object;Ljava/lang/Object;DDDFFLjava/lang/Object;)V";
const char* kOperationCall = "([Ljava/lang/Object;)Ljava/lang/Object;";
constexpr jsize kRenderArgs = 7;

struct Gl {
    void (*get_float)(unsigned, float*) = nullptr;
    void (*depth_range)(double, double) = nullptr;
    void (*get_integer)(unsigned, int*) = nullptr;
    void (*active_texture)(unsigned) = nullptr;
    void (*tex_coord)(unsigned, float, float) = nullptr;
};

struct Boxing {
    jclass object = nullptr;
    jclass doubles = nullptr;
    jclass floats = nullptr;
    jmethodID double_of = nullptr;
    jmethodID float_of = nullptr;
    jmethodID call = nullptr;
};

struct Saved {
    float depth[2] = {};
    float lightmap[4] = {};
};

State state = State::Unknown;
Gl gl;
jvmtiEnv* patcher = nullptr;
jclass manager = nullptr;
jclass helper = nullptr;
jclass living_class = nullptr;
jclass player_class = nullptr;
jclass mob_type = nullptr;
jmethodID render_call = nullptr;
bool wrapped = false;
Boxing boxing;
jclass culler = nullptr;
std::string entity_name;
jobject argentum_config = nullptr;
jfieldID instancing_fid = nullptr;
jboolean instancing_was = JNI_TRUE;
bool holding_instancing = false;
std::vector<jclass> seen_classes;
std::string helper_name;
std::string render_method;
std::string render_desc;
std::string manager_sig;
std::string wrapped_tail;
bool active = false;
bool show_mobs = false;
bool show_animals = false;

template<typename Fn> bool load_gl(void* library, const char* name, Fn& target) {
    target = reinterpret_cast<Fn>(dlsym(library ? library : RTLD_DEFAULT, name));

    return target != nullptr;
}

bool resolve_gl() {
    void* library = dlopen(kGlLibrary, RTLD_NOW | RTLD_NOLOAD);
    bool found = load_gl(library, "glGetFloatv", gl.get_float) && load_gl(library, "glDepthRange", gl.depth_range) &&
                 load_gl(library, "glGetIntegerv", gl.get_integer);
    bool active_found = load_gl(library, "glActiveTexture", gl.active_texture) || load_gl(library, "glActiveTextureARB", gl.active_texture);
    bool coord_found = load_gl(library, "glMultiTexCoord2f", gl.tex_coord) || load_gl(library, "glMultiTexCoord2fARB", gl.tex_coord);

    return found && active_found && coord_found;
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

bool seen(JNIEnv* env, jclass cls) {
    for(jclass known : seen_classes) {
        if(env->IsSameObject(known, cls)) {
            return true;
        }
    }

    seen_classes.push_back(static_cast<jclass>(env->NewGlobalRef(cls)));

    return false;
}

void learn_mob_type(JNIEnv* env, jobject entity) {
    jclass cls = env->GetObjectClass(entity);

    if(!seen(env, cls)) {
        jni_util::walk_hierarchy(env, cls, [&](jclass current) {
            mob_type = mob_interface_of(env, current);

            return mob_type != nullptr;
        });
    }

    env->DeleteLocalRef(cls);
}

bool is_mob(JNIEnv* env, jobject entity) {
    if(!mob_type) {
        learn_mob_type(env, entity);
    }

    return mob_type && env->IsInstanceOf(entity, mob_type);
}

bool wanted(JNIEnv* env, jobject entity) {
    if(!active) {
        return false;
    }

    if(env->IsInstanceOf(entity, player_class)) {
        return true;
    }

    if((!show_mobs && !show_animals) || !env->IsInstanceOf(entity, living_class)) {
        return false;
    }

    return is_mob(env, entity) ? show_mobs : show_animals;
}

void read_lightmap(float* coords) {
    int unit = 0;
    gl.get_integer(kActiveTexture, &unit);
    gl.active_texture(kLightmapUnit);
    gl.get_float(kCurrentTexCoords, coords);
    gl.active_texture(static_cast<unsigned>(unit));
}

Saved push_chams() {
    Saved saved;
    gl.get_float(kDepthRange, saved.depth);
    read_lightmap(saved.lightmap);
    gl.depth_range(0.0, kChamsFar);
    gl.tex_coord(kLightmapUnit, kFullBright, kFullBright);

    return saved;
}

void pop_chams(const Saved& saved) {
    gl.depth_range(saved.depth[0], saved.depth[1]);
    gl.tex_coord(kLightmapUnit, saved.lightmap[0], saved.lightmap[1]);
}

jboolean JNICALL native_visible(JNIEnv* env, jclass, jobject entity) {
    return wanted(env, entity) ? JNI_TRUE : JNI_FALSE;
}

void JNICALL native_render(JNIEnv* env, jclass, jobject render, jobject entity, jdouble x, jdouble y, jdouble z, jfloat yaw, jfloat partial) {
    bool chams = wanted(env, entity);
    Saved saved = chams ? push_chams() : Saved();
    env->CallVoidMethod(render, render_call, entity, x, y, z, yaw, partial);

    if(chams) {
        pop_chams(saved);
    }
}

jobjectArray boxed_args(JNIEnv* env, jobject render, jobject entity, jdouble x, jdouble y, jdouble z, jfloat yaw, jfloat partial) {
    jobject values[kRenderArgs] = {
        render,
        entity,
        env->CallStaticObjectMethod(boxing.doubles, boxing.double_of, x),
        env->CallStaticObjectMethod(boxing.doubles, boxing.double_of, y),
        env->CallStaticObjectMethod(boxing.doubles, boxing.double_of, z),
        env->CallStaticObjectMethod(boxing.floats, boxing.float_of, yaw),
        env->CallStaticObjectMethod(boxing.floats, boxing.float_of, partial),
    };
    jobjectArray args = env->NewObjectArray(kRenderArgs, boxing.object, nullptr);

    for(jsize i = 0; i < kRenderArgs; i++) {
        env->SetObjectArrayElement(args, i, values[i]);
    }

    for(jsize i = 2; i < kRenderArgs; i++) {
        env->DeleteLocalRef(values[i]);
    }

    return args;
}

void JNICALL native_wrapped(JNIEnv* env, jclass, jobject self, jobject render, jobject entity, jdouble x, jdouble y, jdouble z, jfloat yaw, jfloat partial,
    jobject operation) {
    if(!wanted(env, entity)) {
        env->CallVoidMethod(self, render_call, render, entity, x, y, z, yaw, partial, operation);

        return;
    }

    jobjectArray args = boxed_args(env, render, entity, x, y, z, yaw, partial);
    Saved saved = push_chams();
    jobject ret = env->CallObjectMethod(operation, boxing.call, args);
    pop_chams(saved);
    jni_util::drop(env, {args, ret});
}

bool wrapped_render(const class_patch::Instruction& ins) {
    bool shaped = (ins.op == 0xB6 || ins.op == 0xB7) && ins.desc.rfind("(L", 0) == 0 && ins.desc.size() > wrapped_tail.size() + 2 &&
                  ins.desc.compare(ins.desc.size() - wrapped_tail.size(), std::string::npos, wrapped_tail) == 0;

    return shaped && ins.desc.find(';') == ins.desc.size() - wrapped_tail.size();
}

const class_patch::Instruction* first_render(const std::vector<class_patch::Instruction>& code) {
    for(const class_patch::Instruction& ins : code) {
        if((ins.op == 0xB6 && ins.desc == render_desc) || wrapped_render(ins)) {
            return &ins;
        }
    }

    return nullptr;
}

bool renders_entity(const std::vector<class_patch::Instruction>& code) {
    return first_render(code) != nullptr;
}

bool learn_render_call(JNIEnv* env, const class_patch::FoundMethod& found) {
    const class_patch::Instruction* ins = first_render(found.code);
    jclass owner = jni_util::load_class(env, found.cls, ins->owner);
    render_call = jni_util::method_id(env, owner, ins->name.c_str(), ins->desc.c_str());
    wrapped = wrapped_render(*ins);
    jni_util::drop(env, {owner});

    return render_call != nullptr;
}

bool find_manager(JNIEnv* env, jobject player) {
    jclass base = jni_util::base_class(env, player);
    entity_name = jni_util::class_name(patcher, base);
    env->DeleteLocalRef(base);
    render_desc = "(L" + entity_name + ";DDDFF)V";
    manager_sig = "(L" + entity_name + ";DDDFFZ)Z";
    wrapped_tail = ";L" + entity_name + ";DDDFFL" + class_patch::kOperationClass + ";)V";
    class_patch::FoundMethod found = class_patch::find_loaded_method(env, patcher, manager_sig, renders_entity);

    if(!found.cls || !learn_render_call(env, found)) {
        jni_util::drop(env, {found.cls});

        return false;
    }

    manager = static_cast<jclass>(env->NewGlobalRef(found.cls));
    render_method = found.name;
    env->DeleteLocalRef(found.cls);

    return true;
}

jclass global_class(JNIEnv* env, const char* name) {
    jclass cls = jni_util::load_class(env, manager, name);
    jclass global = cls ? static_cast<jclass>(env->NewGlobalRef(cls)) : nullptr;
    jni_util::drop(env, {cls});

    return global;
}

bool learn_boxing(JNIEnv* env) {
    jclass operation = jni_util::load_class(env, manager, class_patch::kOperationClass);
    boxing.call = jni_util::method_id(env, operation, "call", kOperationCall);
    jni_util::drop(env, {operation});
    boxing.object = global_class(env, "java/lang/Object");
    boxing.doubles = global_class(env, "java/lang/Double");
    boxing.floats = global_class(env, "java/lang/Float");
    boxing.double_of = env->GetStaticMethodID(boxing.doubles, "valueOf", "(D)Ljava/lang/Double;");
    boxing.float_of = env->GetStaticMethodID(boxing.floats, "valueOf", "(F)Ljava/lang/Float;");

    return boxing.call && boxing.double_of && boxing.float_of && !jni_util::clear(env);
}

void learn_argentum(JNIEnv* env) {
    culler = global_class(env, kCuller);
    jclass cls = jni_util::load_class(env, manager, kArgentum);
    jfieldID config_fid = cls ? env->GetStaticFieldID(cls, "CONFIG", kArgentumConfig) : nullptr;
    config_fid = jni_util::clear(env) ? nullptr : config_fid;
    jobject config = config_fid ? env->GetStaticObjectField(cls, config_fid) : nullptr;
    jclass config_class = config ? env->GetObjectClass(config) : nullptr;
    instancing_fid = jni_util::field_id(env, config_class, "entityInstancing", "Z");
    argentum_config = instancing_fid ? env->NewGlobalRef(config) : nullptr;
    jni_util::drop(env, {cls, config, config_class});
}

void hold_instancing(JNIEnv* env, bool hold) {
    if(!argentum_config || hold == holding_instancing) {
        return;
    }

    if(hold) {
        instancing_was = env->GetBooleanField(argentum_config, instancing_fid);
    }

    env->SetBooleanField(argentum_config, instancing_fid, hold ? JNI_FALSE : instancing_was);
    holding_instancing = hold;
}

jclass chain_class(JNIEnv* env, const std::vector<std::string>& chain, size_t from_top) {
    if(chain.size() <= from_top) {
        return nullptr;
    }

    jclass cls = jni_util::load_class(env, manager, chain[chain.size() - 1 - from_top]);
    jclass global = cls ? static_cast<jclass>(env->NewGlobalRef(cls)) : nullptr;
    jni_util::drop(env, {cls});

    return global;
}

bool learn_entity_types(JNIEnv* env, jobject player) {
    jclass cls = env->GetObjectClass(player);
    std::vector<std::string> chain = jni_util::class_chain(env, cls);
    env->DeleteLocalRef(cls);
    living_class = chain_class(env, chain, 1);
    player_class = chain_class(env, chain, 2);

    return living_class && player_class;
}

bool define_helper(JNIEnv* env) {
    helper_name = jni_util::class_name(patcher, manager) + "$Chams";
    jclass cls = jni_util::load_class(env, manager, helper_name);

    if(!cls) {
        class_patch::ClassWriter writer;
        uint16_t this_class = writer.class_ref(helper_name);
        uint16_t super_class = writer.class_ref("java/lang/Object");
        writer.add_native("render", kRenderSig);
        writer.add_native("visible", kVisibleSig);
        writer.add_native("render_wrapped", kWrappedSig);
        std::vector<uint8_t> bytes = writer.finish(this_class, super_class);
        jobject loader = jni_util::class_loader(env, manager);
        cls = env->DefineClass(helper_name.c_str(), loader, reinterpret_cast<const jbyte*>(bytes.data()), static_cast<jsize>(bytes.size()));
        cls = jni_util::clear(env) ? nullptr : cls;
        jni_util::drop(env, {loader});
    }

    if(!cls) {
        return false;
    }

    JNINativeMethod natives[] = {
        {const_cast<char*>("render"), const_cast<char*>(kRenderSig), reinterpret_cast<void*>(native_render)},
        {const_cast<char*>("visible"), const_cast<char*>(kVisibleSig), reinterpret_cast<void*>(native_visible)},
        {const_cast<char*>("render_wrapped"), const_cast<char*>(kWrappedSig), reinterpret_cast<void*>(native_wrapped)},
    };
    bool registered = env->RegisterNatives(cls, natives, static_cast<jint>(std::size(natives))) == JNI_OK && !jni_util::clear(env);

    if(registered) {
        helper = static_cast<jclass>(env->NewGlobalRef(cls));
    }

    env->DeleteLocalRef(cls);

    return helper != nullptr;
}

std::vector<unsigned char> patch_manager(const unsigned char* data, size_t length) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, render_method, manager_sig, info);

    if(!code_pos) {
        return {};
    }

    std::vector<class_patch::Instruction> code = class_patch::decode_method(data, info, code_pos);
    const class_patch::Instruction* ins = first_render(code);

    if(!ins || wrapped_render(*ins) != wrapped) {
        return {};
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t ref = wrapped ? pool.method_ref(pool.class_ref(helper_name), "render_wrapped", kWrappedSig)
                           : pool.method_ref(pool.class_ref(helper_name), "render", kRenderSig);
    std::vector<unsigned char> result = pool.extend(data, length, info);
    class_patch::put_instruction(result, code_pos + 14 + pool.pool_size() + ins->pc, 0xB8, ref);

    return result;
}

std::vector<unsigned char> patch_culler(const unsigned char* data, size_t length) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, "isEntityVisible", "(L" + entity_name + ";)Z", info);

    if(!code_pos) {
        return {};
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t visible = pool.method_ref(pool.class_ref(helper_name), "visible", kVisibleSig);
    std::vector<uint8_t> prefix = {
        0x2B,
        0xB8, static_cast<uint8_t>(visible >> 8), static_cast<uint8_t>(visible),
        0x99, 0x00, 0x05,
        0x04,
        0xAC,
    };

    return class_patch::insert_prefix(data, length, info, code_pos, pool, prefix, 1);
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(!redefined || !helper) {
        return;
    }

    if(env->IsSameObject(redefined, manager)) {
        class_patch::hand_back(jvmti, patch_manager(data, static_cast<size_t>(length)), new_length, new_data);
    }

    if(culler && env->IsSameObject(redefined, culler)) {
        class_patch::hand_back(jvmti, patch_culler(data, static_cast<size_t>(length)), new_length, new_data);
    }
}

bool ready(JNIEnv* env, jobject player) {
    if(state != State::Unknown) {
        return state == State::Ready;
    }

    state = State::Unavailable;
    patcher = class_patch::create(env, on_class_file);

    if(!patcher || !resolve_gl()) {
        wraith_log << "[Wraith] Chams: OpenGL not found" << std::endl;

        return false;
    }

    bool found = find_manager(env, player) && (!wrapped || learn_boxing(env));

    if(!found || !learn_entity_types(env, player) || !define_helper(env)) {
        wraith_log << "[Wraith] Chams: entity renderer not found" << std::endl;

        return false;
    }

    learn_argentum(env);
    bool ok = class_patch::retransform(env, patcher, manager);
    bool culled = culler && class_patch::retransform(env, patcher, culler);
    state = ok ? State::Ready : State::Unavailable;
    wraith_log << "[Wraith] Chams: patched " << jni_util::class_name(patcher, manager) << "." << render_method << " wrapped=" << wrapped << " argentum=" << (argentum_config != nullptr) << "/" << culled
               << " ok=" << ok << std::endl;

    return ok;
}

void update(JNIEnv* env, Module& module, bool) {
    jobject player = module.enabled && state == State::Unknown ? Game::instance().local_player(env) : nullptr;

    if(player) {
        ready(env, player);
    }

    active = module.enabled && state == State::Ready;
    hold_instancing(env, active);
    show_mobs = module.setting("Mobs")->bool_val;
    show_animals = module.setting("Animals")->bool_val;
    jni_util::drop(env, {player});
}
}
}
