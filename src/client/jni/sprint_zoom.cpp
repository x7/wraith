#include "sprint_zoom.h"
#include "class_patch.h"
#include "game.h"
#include "jni_util.h"
#include "player.h"
#include "world_render.h"
#include "../core/log.h"

#include <algorithm>
#include <string>
#include <vector>

namespace wraith::sprint_zoom {
namespace {
constexpr double kZoomLimit = 1.5;
constexpr size_t kZoomWrites = 3;

jfieldID renderer_fid = nullptr;
jfieldID zoom_fid = nullptr;
jfieldID last_zoom_fid = nullptr;
bool learned = false;
bool holding = false;
bool sprinting = false;
float held = 0.0f;

std::vector<std::string> float_writes(const std::vector<class_patch::Instruction>& code) {
    std::vector<std::string> names;

    for(const class_patch::Instruction& ins : code) {
        if(ins.op == 0xB5 && ins.desc == "F") {
            names.push_back(ins.name);
        }
    }

    return names;
}

bool eases_zoom(const std::vector<class_patch::Instruction>& code) {
    std::vector<std::string> names = float_writes(code);
    bool limited = std::any_of(code.begin(), code.end(), [](const class_patch::Instruction& ins) {
        return ins.number == kZoomLimit;
    });

    if(!limited || names.size() <= kZoomWrites) {
        return false;
    }

    const std::string& zoom = names.back();

    return std::count(names.end() - kZoomWrites, names.end(), zoom) == kZoomWrites && names[names.size() - kZoomWrites - 1] != zoom;
}

void learn(JNIEnv* env) {
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    class_patch::FoundMethod found = class_patch::find_minecraft_method(env, jvmti, "()V", eases_zoom);
    learned = true;

    if(found.cls) {
        std::vector<std::string> names = float_writes(found.code);
        jclass minecraft_class = env->GetObjectClass(Game::instance().minecraft());
        renderer_fid = jni_util::field_of_type(env, minecraft_class, "L" + jni_util::class_name(jvmti, found.cls) + ";");
        zoom_fid = jni_util::field_id(env, found.cls, names.back().c_str(), "F");
        last_zoom_fid = jni_util::field_id(env, found.cls, names[names.size() - kZoomWrites - 1].c_str(), "F");
        env->DeleteLocalRef(minecraft_class);
    }

    wraith_log << "[Wraith] Sprint zoom: method=" << found.name << " ok=" << (renderer_fid && zoom_fid && last_zoom_fid) << std::endl;
}

jobject renderer(JNIEnv* env) {
    bool known = renderer_fid && zoom_fid && last_zoom_fid;

    return known ? env->GetObjectField(Game::instance().minecraft(), renderer_fid) : nullptr;
}

void apply(JNIEnv* env) {
    jobject target = holding && !sprinting ? renderer(env) : nullptr;

    if(target) {
        env->SetFloatField(target, zoom_fid, held);
        env->SetFloatField(target, last_zoom_fid, held);
    }

    jni_util::drop(env, {target});
}
}

void hold(JNIEnv* env, jobject self) {
    if(!learned) {
        learn(env);
    }

    sprinting = player::sprinting(env, self);
    jobject source = sprinting ? renderer(env) : nullptr;

    if(source) {
        held = env->GetFloatField(source, zoom_fid);
        holding = world_render::frame_start(env, apply);
    }

    jni_util::drop(env, {source});
}

void release() {
    holding = false;
}
}
