#include "../module.h"
#include "../../core/log.h"
#include "../../jni/class_patch.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"

#include <iterator>
#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool);

Module create() {
    Module module;
    module.name = "No Slow";
    module.category = "Movement";
    module.description = "Lets you sprint and keep your speed while blocking, eating or using a bow";
    Setting slowdown = make_slider("Slowdown", 0.0f, 0.0f, 100.0f, 5.0f);
    slowdown.suffix = "%";
    module.settings.push_back(slowdown);
    module.update = update;

    return module;
}

RegisterModule registration(create);

enum class State {
    Unknown,
    Ready,
    Unavailable
};

struct Site {
    size_t pos;
    bool slow;
};

constexpr double kVanillaSlow = 0.2;
constexpr size_t kForwardReach = 32;
constexpr unsigned char kShape[] = {0xB6, 0x99, 0x2A, 0xB6, 0x9A, 0x2A, 0xB4, 0x59, 0xB4};
const char* kCheckSig = "(Ljava/lang/Object;)Z";

State state = State::Unknown;
jvmtiEnv* patcher = nullptr;
jclass mover = nullptr;
jclass helper = nullptr;
std::string helper_name;
std::vector<std::string> update_methods;
jmethodID using_item = nullptr;
jmethodID riding = nullptr;
jfieldID input_fid = nullptr;
jfieldID strafe_fid = nullptr;
jfieldID forward_fid = nullptr;
bool active = false;
float slowdown = 0.0f;

void scale_input(JNIEnv* env, jobject player) {
    jobject input = env->GetObjectField(player, input_fid);

    if(!input) {
        return;
    }

    float keep = static_cast<float>(1.0 - slowdown / 100.0 * (1.0 - kVanillaSlow));
    env->SetFloatField(input, strafe_fid, env->GetFloatField(input, strafe_fid) * keep);
    env->SetFloatField(input, forward_fid, env->GetFloatField(input, forward_fid) * keep);
    env->DeleteLocalRef(input);
}

jboolean JNICALL native_slowed(JNIEnv* env, jclass, jobject player) {
    jboolean used = env->CallBooleanMethod(player, using_item);

    if(!active || !used) {
        return used;
    }

    if(!env->CallBooleanMethod(player, riding)) {
        scale_input(env, player);
    }

    return JNI_FALSE;
}

jboolean JNICALL native_using(JNIEnv* env, jclass, jobject player) {
    return active ? JNI_FALSE : env->CallBooleanMethod(player, using_item);
}

bool shaped(const std::vector<class_patch::Instruction>& code, size_t idx) {
    for(size_t k = 0; k < std::size(kShape); k++) {
        if(code[idx + k].op != kShape[k]) {
            return false;
        }
    }

    unsigned char factor = code[idx + std::size(kShape)].op;
    bool constant = factor == 0x12 || factor == 0x13;

    return constant && code[idx].desc == "()Z" && code[idx + 3].desc == "()Z" && code[idx + 8].desc == "F";
}

size_t slow_site(const std::vector<class_patch::Instruction>& code) {
    for(size_t idx = 0; idx + std::size(kShape) < code.size(); idx++) {
        if(shaped(code, idx)) {
            return idx;
        }
    }

    return code.size();
}

const class_patch::Instruction* forward_field(const std::vector<class_patch::Instruction>& code, size_t slow) {
    const class_patch::Instruction& strafe = code[slow + 8];
    size_t end = std::min(code.size(), slow + 9 + kForwardReach);

    for(size_t idx = slow + 9; idx < end; idx++) {
        const class_patch::Instruction& ins = code[idx];

        if(ins.op == 0xB4 && ins.desc == "F" && ins.owner == strafe.owner && ins.name != strafe.name) {
            return &ins;
        }
    }

    return nullptr;
}

std::vector<size_t> sprint_sites(const std::vector<class_patch::Instruction>& code, size_t slow) {
    std::vector<size_t> sites;
    const class_patch::Instruction& check = code[slow];

    for(size_t idx = 0; idx < code.size(); idx++) {
        const class_patch::Instruction& ins = code[idx];
        bool same = ins.op == 0xB6 && ins.owner == check.owner && ins.name == check.name && ins.desc == check.desc;

        if(idx != slow && same && ins.next == 0x9A) {
            sites.push_back(idx);
        }
    }

    return sites;
}

bool learn_site(JNIEnv* env, jclass cls, const std::vector<class_patch::Instruction>& code, size_t slow) {
    if(input_fid) {
        return true;
    }

    const class_patch::Instruction& strafe = code[slow + 8];
    const class_patch::Instruction* forward = forward_field(code, slow);
    jclass input = forward ? jni_util::load_class(env, cls, strafe.owner) : nullptr;
    using_item = jni_util::method_id(env, cls, code[slow].name.c_str(), "()Z");
    riding = jni_util::method_id(env, cls, code[slow + 3].name.c_str(), "()Z");
    strafe_fid = input ? jni_util::field_id(env, input, strafe.name.c_str(), "F") : nullptr;
    forward_fid = input ? jni_util::field_id(env, input, forward->name.c_str(), "F") : nullptr;
    input_fid = jni_util::field_id(env, cls, code[slow + 6].name.c_str(), code[slow + 6].desc.c_str());
    jni_util::drop(env, {input});

    return using_item && riding && strafe_fid && forward_fid && input_fid;
}

bool learn_update(JNIEnv* env, jclass cls) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, cls)) {
        std::vector<class_patch::Instruction> code = method.sig == "()V" && !(method.mods & jni_util::kNoBody) ? class_patch::live_code(patcher, cls, method.id)
                                                                                                            : std::vector<class_patch::Instruction>();
        size_t slow = slow_site(code);

        if(slow < code.size() && learn_site(env, cls, code, slow)) {
            update_methods.push_back(method.name);
        }
    }

    if(update_methods.empty()) {
        return false;
    }

    mover = static_cast<jclass>(env->NewGlobalRef(cls));

    return true;
}

bool find_update(JNIEnv* env, jobject player) {
    jclass cls = env->GetObjectClass(player);
    bool found = false;
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        found = learn_update(env, current);

        return found;
    });
    env->DeleteLocalRef(cls);

    return found;
}

std::vector<Site> sites_in(const unsigned char* data, const std::string& name, class_patch::ClassInfo& info) {
    size_t code_pos = class_patch::find_code(data, name, "()V", info);
    std::vector<class_patch::Instruction> code = code_pos ? class_patch::decode_method(data, info, code_pos) : std::vector<class_patch::Instruction>();
    size_t slow = slow_site(code);

    if(slow == code.size()) {
        return {};
    }

    std::vector<Site> sites = {{code_pos + 14 + code[slow].pc, true}};

    for(size_t idx : sprint_sites(code, slow)) {
        sites.push_back({code_pos + 14 + code[idx].pc, false});
    }

    return sites;
}

std::vector<unsigned char> patch_update(const unsigned char* data, size_t length) {
    class_patch::ClassInfo info;
    std::vector<Site> sites;

    for(const std::string& name : update_methods) {
        std::vector<Site> found = sites_in(data, name, info);
        sites.insert(sites.end(), found.begin(), found.end());
    }

    if(sites.empty()) {
        return {};
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t helper_ref = pool.class_ref(helper_name);
    uint16_t slowed_ref = pool.method_ref(helper_ref, "slowed", kCheckSig);
    uint16_t using_ref = pool.method_ref(helper_ref, "using", kCheckSig);
    std::vector<unsigned char> result = pool.extend(data, length, info);

    for(const Site& site : sites) {
        class_patch::put_instruction(result, site.pos + pool.pool_size(), 0xB8, site.slow ? slowed_ref : using_ref);
    }

    return result;
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(redefined && helper && env->IsSameObject(redefined, mover)) {
        class_patch::hand_back(jvmti, patch_update(data, static_cast<size_t>(length)), new_length, new_data);
    }
}

void ready(JNIEnv* env, jobject player) {
    state = State::Unavailable;
    patcher = class_patch::create(env, on_class_file);

    if(!patcher || !find_update(env, player)) {
        wraith_log << "[Wraith] No Slow: living update not found" << std::endl;

        return;
    }

    helper_name = jni_util::class_name(patcher, mover) + "$NoSlow";
    helper = class_patch::native_helper(env, mover, helper_name, {
        {"slowed", kCheckSig, reinterpret_cast<void*>(native_slowed)},
        {"using", kCheckSig, reinterpret_cast<void*>(native_using)},
    });
    bool ok = helper && class_patch::retransform(env, patcher, mover);
    state = ok ? State::Ready : State::Unavailable;
    wraith_log << "[Wraith] No Slow: patched " << helper_name << " methods=" << update_methods.size() << " ok=" << ok << std::endl;
}

void update(JNIEnv* env, Module& module, bool) {
    jobject player = module.enabled && state == State::Unknown ? Game::instance().local_player(env) : nullptr;

    if(player) {
        ready(env, player);
    }

    active = module.enabled && state == State::Ready;
    slowdown = module.setting("Slowdown")->float_val;
    jni_util::drop(env, {player});
}
}
}
