#include "../module.h"
#include "../../core/log.h"
#include "../../gui/gui.h"
#include "../../input/input.h"
#include "../../jni/class_patch.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/mc_mappings.h"
#include "../../jni/player.h"
#include "../../jni/world_render.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Freecam";
    module.category = "Visuals";
    module.description = "Flies the camera around while you stay in place";
    Setting speed = make_slider("Speed", 10.0f, 1.0f, 50.0f, 1.0f);
    speed.suffix = "b/s";
    module.settings.push_back(speed);
    module.update = update;

    return module;
}

RegisterModule registration(create);

constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
const char* kHeldSig = "(Ljava/lang/Object;)Z";
const char* const kBlocked[] = {"key.attack", "key.use", "key.pickItem", "key.drop"};

jvmtiEnv* patcher = nullptr;
jclass helper = nullptr;
bool gate = false;
jclass keybind_class = nullptr;
jclass user_class = nullptr;
std::string helper_name;
std::vector<std::string> keybind_checks;
std::string user_check;
bool patch_tried = false;
bool patched = false;

jfieldID view_fid = nullptr;
jfieldID input_fid = nullptr;
jobject camera = nullptr;
jobject body = nullptr;
jobject saved_input = nullptr;
double cam_pos[3] = {};
float cam_yaw = 0.0f;
float cam_pitch = 0.0f;
float body_yaw = 0.0f;
float body_pitch = 0.0f;
bool live = false;

void copy_field(JNIEnv* env, jobject from, jobject to, const jni_util::FieldInfo& field) {
    jfieldID id = field.id;

    switch(field.sig[0]) {
    case 'Z':
        env->SetBooleanField(to, id, env->GetBooleanField(from, id));
        return;
    case 'B':
        env->SetByteField(to, id, env->GetByteField(from, id));
        return;
    case 'C':
        env->SetCharField(to, id, env->GetCharField(from, id));
        return;
    case 'S':
        env->SetShortField(to, id, env->GetShortField(from, id));
        return;
    case 'I':
        env->SetIntField(to, id, env->GetIntField(from, id));
        return;
    case 'J':
        env->SetLongField(to, id, env->GetLongField(from, id));
        return;
    case 'F':
        env->SetFloatField(to, id, env->GetFloatField(from, id));
        return;
    case 'D':
        env->SetDoubleField(to, id, env->GetDoubleField(from, id));
        return;
    default:
        break;
    }

    jobject value = env->GetObjectField(from, id);
    env->SetObjectField(to, id, value);
    jni_util::drop(env, {value});
}

void copy_class(JNIEnv* env, jclass cls, jobject from, jobject to) {
    for(const jni_util::FieldInfo& field : jni_util::fields_of(jni_util::jvmti(env), cls)) {
        if(!(field.mods & jni_util::kStatic)) {
            copy_field(env, from, to, field);
        }
    }
}

jobject clone(JNIEnv* env, jobject source) {
    jclass cls = env->GetObjectClass(source);
    jobject copy = env->AllocObject(cls);

    if(!jni_util::clear(env) && copy) {
        jni_util::walk_hierarchy(env, cls, [&](jclass current) {
            copy_class(env, current, source, copy);

            return false;
        });
    }

    env->DeleteLocalRef(cls);

    return copy;
}

jfieldID view_in(JNIEnv* env, jclass cls, jobject self) {
    Game& game = Game::instance();

    for(const jni_util::FieldInfo& field : jni_util::fields_of(jni_util::jvmti(env), cls)) {
        bool candidate = !(field.mods & jni_util::kStatic) && field.sig[0] == 'L' && field.id != game.player_fid;
        jobject value = candidate ? env->GetObjectField(game.minecraft(), field.id) : nullptr;
        bool same = value && env->IsSameObject(value, self);
        jni_util::drop(env, {value});

        if(same) {
            return field.id;
        }
    }

    return nullptr;
}

void learn_view(JNIEnv* env, jobject self) {
    jclass cls = env->GetObjectClass(Game::instance().minecraft());
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        view_fid = view_in(env, current, self);

        return view_fid != nullptr;
    });
    env->DeleteLocalRef(cls);
    wraith_log << "[Wraith] Freecam: view=" << (view_fid != nullptr) << std::endl;
}

void learn_input(JNIEnv* env, jobject self) {
    McNames& names = McNames::instance();
    jclass cls = names.movement_input_field ? env->GetObjectClass(self) : nullptr;
    input_fid = cls ? jni_util::field_id(env, cls, names.movement_input_field, names.movement_input_sig) : nullptr;
    jni_util::clear(env);
    jni_util::drop(env, {cls});
}

jclass base_class(JNIEnv* env, jobject obj) {
    jclass cls = env->GetObjectClass(obj);
    jclass parent = env->GetSuperclass(cls);
    jclass grand = parent ? env->GetSuperclass(parent) : nullptr;

    while(grand) {
        env->DeleteLocalRef(cls);
        cls = parent;
        parent = grand;
        grand = env->GetSuperclass(parent);
    }

    jni_util::drop(env, {parent});

    return cls;
}

jobject idle_input(JNIEnv* env, jobject current) {
    jclass base = base_class(env, current);
    jobject idle = env->AllocObject(base);
    env->DeleteLocalRef(base);

    return jni_util::clear(env) ? nullptr : idle;
}

void read_angles(JNIEnv* env, jobject entity, float& yaw, float& pitch) {
    const player::Rotations* rot = player::rotations(env, entity);
    yaw = env->GetFloatField(entity, rot->fids[player::Yaw]);
    pitch = env->GetFloatField(entity, rot->fids[player::Pitch]);
}

void write_angles(JNIEnv* env, jobject entity, float yaw, float pitch) {
    const player::Rotations* rot = player::rotations(env, entity);
    env->SetFloatField(entity, rot->fids[player::Yaw], yaw);
    env->SetFloatField(entity, rot->fids[player::PrevYaw], yaw);
    env->SetFloatField(entity, rot->fids[player::Pitch], pitch);
    env->SetFloatField(entity, rot->fids[player::PrevPitch], pitch);
}

bool is_blocked(JNIEnv* env, jobject obj) {
    Input& input = Input::instance();

    for(const char* description : kBlocked) {
        jobject key = input.keybind(description);

        if(key && env->IsSameObject(key, obj)) {
            return true;
        }
    }

    return false;
}

jboolean JNICALL native_held(JNIEnv* env, jclass, jobject obj) {
    bool held = live && (env->IsSameObject(obj, body) || is_blocked(env, obj));

    return held ? JNI_TRUE : JNI_FALSE;
}

bool constant(const std::vector<class_patch::Instruction>& code, unsigned char op) {
    return code.size() == 2 && code[0].op == op && code[1].op == 0xAC;
}

bool checkable(const jni_util::MethodInfo& method) {
    return method.sig == "()Z" && !(method.mods & (jni_util::kNoBody | jni_util::kStatic));
}

jmethodID declared(JNIEnv* env, jclass cls, const std::string& name) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(jni_util::jvmti(env), cls)) {
        if(checkable(method) && method.name == name) {
            return method.id;
        }
    }

    return nullptr;
}

bool super_false(JNIEnv* env, jclass cls, const std::string& name) {
    jclass parent = env->GetSuperclass(cls);
    bool found = false;

    if(parent) {
        jni_util::walk_hierarchy(env, parent, [&](jclass current) {
            jmethodID method = declared(env, current, name);
            found = method && constant(class_patch::live_code(patcher, current, method), 0x03);

            return method != nullptr;
        });
    }

    jni_util::drop(env, {parent});

    return found;
}

bool learn_user_in(JNIEnv* env, jclass cls) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, cls)) {
        bool always = checkable(method) && constant(class_patch::live_code(patcher, cls, method.id), 0x04);

        if(always && super_false(env, cls, method.name)) {
            user_class = static_cast<jclass>(env->NewGlobalRef(cls));
            user_check = method.name;

            return true;
        }
    }

    return false;
}

void learn_user(JNIEnv* env, jobject self) {
    jclass cls = env->GetObjectClass(self);
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        return learn_user_in(env, current);
    });
    env->DeleteLocalRef(cls);
}

void learn_keys(JNIEnv* env, jobject attack) {
    jclass cls = env->GetObjectClass(attack);
    keybind_class = static_cast<jclass>(env->NewGlobalRef(cls));

    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, cls)) {
        if(checkable(method)) {
            keybind_checks.push_back(method.name);
        }
    }

    env->DeleteLocalRef(cls);
}

std::vector<unsigned char> prefix_held(const std::vector<unsigned char>& bytes, const std::string& name) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(bytes.data(), name, "()Z", info);

    if(!code_pos) {
        return bytes;
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t held_ref = pool.method_ref(pool.class_ref(helper_name), "held", kHeldSig);
    std::vector<uint8_t> prefix = {
        0x2A,
        0xB8, static_cast<uint8_t>(held_ref >> 8), static_cast<uint8_t>(held_ref),
        0x99, 0x00, 0x05,
        0x03,
        0xAC,
    };
    std::vector<unsigned char> out = class_patch::insert_prefix(bytes.data(), bytes.size(), info, code_pos, pool, gate ? class_patch::gated(pool, helper_name, prefix) : prefix, 1);

    return out.empty() ? bytes : out;
}

std::vector<unsigned char> patch_checks(const unsigned char* data, size_t length, const std::vector<std::string>& names) {
    std::vector<unsigned char> bytes(data, data + length);

    for(const std::string& name : names) {
        bytes = prefix_held(bytes, name);
    }

    return bytes;
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(!redefined || !helper) {
        return;
    }

    if(env->IsSameObject(redefined, keybind_class)) {
        class_patch::hand_back(jvmti, patch_checks(data, static_cast<size_t>(length), keybind_checks), new_length, new_data);
    }

    if(user_class && env->IsSameObject(redefined, user_class)) {
        class_patch::hand_back(jvmti, patch_checks(data, static_cast<size_t>(length), {user_check}), new_length, new_data);
    }
}

bool setup_patches(JNIEnv* env, jobject self) {
    patch_tried = true;
    patcher = class_patch::create(env, on_class_file);
    jobject attack = Input::instance().keybind("key.attack");

    if(!patcher || !attack) {
        return false;
    }

    learn_keys(env, attack);
    learn_user(env, self);
    helper_name = jni_util::class_name(patcher, keybind_class) + "$Freecam";
    helper = class_patch::native_helper(env, keybind_class, helper_name, {
        {"held", kHeldSig, reinterpret_cast<void*>(native_held)},
    });
    gate = class_patch::has_gate(env, helper);
    bool keys = helper && class_patch::retransform(env, patcher, keybind_class);
    bool user = keys && user_class && class_patch::retransform(env, patcher, user_class);
    wraith_log << "[Wraith] Freecam: keys=" << keys << " checks=" << keybind_checks.size() << " user=" << user << std::endl;

    return keys;
}

void release_blocked(JNIEnv* env) {
    Input& input = Input::instance();

    for(const char* description : kBlocked) {
        jobject key = input.keybind(description);

        if(key) {
            input.clear_presses(env, key);
        }
    }
}

void on_frame(JNIEnv* env) {
    if(live) {
        env->SetObjectField(Game::instance().minecraft(), view_fid, camera);
    }
}

bool usable(JNIEnv* env, jobject self) {
    if(!view_fid) {
        learn_view(env, self);
    }

    if(!input_fid) {
        learn_input(env, self);
    }

    if(!patch_tried) {
        patched = setup_patches(env, self);
    }

    bool placed = world_render::prepare(env) && world_render::position(env, self, 1.0f, cam_pos);
    bool turns = player::rotations(env, self) != nullptr;
    bool hooked = world_render::frame_start(env, on_frame);
    bool ok = view_fid && input_fid && placed && turns && hooked && patched;

    if(!ok) {
        wraith_log << "[Wraith] Freecam: view=" << (view_fid != nullptr) << " input=" << (input_fid != nullptr) << " position=" << placed
                   << " rotation=" << turns << " frame=" << hooked << " keys=" << patched << std::endl;
    }

    return ok;
}

bool start(JNIEnv* env, jobject self) {
    if(!usable(env, self)) {
        return false;
    }

    jobject current = env->GetObjectField(self, input_fid);
    jobject idle = current ? idle_input(env, current) : nullptr;
    jobject copy = idle ? clone(env, self) : nullptr;

    if(!copy) {
        jni_util::drop(env, {idle, current});

        return false;
    }

    camera = env->NewGlobalRef(copy);
    body = env->NewGlobalRef(self);
    saved_input = env->NewGlobalRef(current);
    env->SetObjectField(self, input_fid, idle);
    read_angles(env, self, body_yaw, body_pitch);
    cam_yaw = body_yaw;
    cam_pitch = body_pitch;
    jni_util::drop(env, {copy, idle, current});

    return true;
}

void stop(JNIEnv* env, jobject self) {
    live = false;
    release_blocked(env);

    if(self) {
        env->SetObjectField(Game::instance().minecraft(), view_fid, self);
    }

    if(env->IsSameObject(self, body)) {
        env->SetObjectField(body, input_fid, saved_input);
    }

    jni_util::drop_global(env, {camera, body, saved_input});
    camera = nullptr;
    body = nullptr;
    saved_input = nullptr;
}

float axis(JNIEnv* env, const char* positive, const char* negative) {
    Input& input = Input::instance();
    float value = input.held(env, positive) ? 1.0f : 0.0f;

    return value - (input.held(env, negative) ? 1.0f : 0.0f);
}

void fly(JNIEnv* env, float speed) {
    float forward = axis(env, "key.forward", "key.back");
    float strafe = axis(env, "key.left", "key.right");
    float len = std::max(1.0f, std::sqrt(forward * forward + strafe * strafe));
    double step = speed * frame_time();
    double yaw = cam_yaw * kDegToRad;
    forward /= len;
    strafe /= len;

    cam_pos[0] += (-std::sin(yaw) * forward + std::cos(yaw) * strafe) * step;
    cam_pos[1] += axis(env, "key.jump", "key.sneak") * step;
    cam_pos[2] += (std::cos(yaw) * forward + std::sin(yaw) * strafe) * step;
}

void steer(JNIEnv* env) {
    float yaw = 0.0f;
    float pitch = 0.0f;
    read_angles(env, body, yaw, pitch);
    cam_yaw += yaw - body_yaw;
    cam_pitch = std::clamp(cam_pitch + pitch - body_pitch, -90.0f, 90.0f);
    write_angles(env, body, body_yaw, body_pitch);
}

void update(JNIEnv* env, Module& module, bool playing) {
    jobject self = Game::instance().local_player(env);
    bool same_body = live && env->IsSameObject(self, body);

    if(self && !patch_tried) {
        patched = setup_patches(env, self);
    }

    if(live && (!module.enabled || !same_body)) {
        stop(env, self);
    }

    if(module.enabled && self && !live) {
        live = start(env, self);
        module.enabled = live;
    }

    class_patch::set_gate(env, helper, live);

    if(!live) {
        jni_util::drop(env, {self});
        return;
    }

    env->SetObjectField(Game::instance().minecraft(), view_fid, body);
    steer(env);

    if(playing) {
        fly(env, module.setting("Speed")->float_val);
    }

    world_render::place(env, camera, cam_pos);
    write_angles(env, camera, cam_yaw, cam_pitch);
    jni_util::drop(env, {self});
}
}
}
