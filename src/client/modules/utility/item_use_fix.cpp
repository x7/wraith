#include "../module.h"
#include "../../core/log.h"
#include "../../jni/class_patch.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"

#include <algorithm>
#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Item Use Fix";
    module.category = "Utility";
    module.description = "Lets you use items while breaking blocks";
    module.update = update;

    return module;
}

RegisterModule registration(create);

enum Check {
    Using,
    Hitting,
    CheckCount
};

enum class State {
    Unknown,
    Ready,
    Unavailable
};

struct Site {
    std::string method;
    std::string sig;
    std::string owner;
    std::string call;
    std::string desc;
    bool wrapped = false;
};

const char* kCheckNatives[CheckCount] = {"using", "hitting"};
const char* kWrappedNatives[CheckCount] = {"using_wrapped", "hitting_wrapped"};
const char* kCheckSig = "(Ljava/lang/Object;)Z";
const char* kWrappedSig = "(Ljava/lang/Object;Ljava/lang/Object;Ljava/lang/Object;)Z";
const std::string kOperationTail = ";Lcom/llamalad7/mixinextras/injector/wrapoperation/Operation;)Z";

State state = State::Unknown;
jvmtiEnv* patcher = nullptr;
jclass minecraft_class = nullptr;
jclass helper = nullptr;
std::string helper_name;
std::string minecraft_name;
std::vector<std::string> player_chain;
Site sites[CheckCount];
jmethodID originals[CheckCount] = {};
bool active = false;

jboolean allowed(JNIEnv* env, Check check, jobject target) {
    if(active) {
        return JNI_FALSE;
    }

    return env->CallBooleanMethod(target, originals[check]);
}

jboolean wrapped_allowed(JNIEnv* env, Check check, jobject owner, jobject target, jobject operation) {
    if(active) {
        return JNI_FALSE;
    }

    return env->CallBooleanMethod(owner, originals[check], target, operation);
}

jboolean JNICALL native_using(JNIEnv* env, jclass, jobject target) {
    return allowed(env, Using, target);
}

jboolean JNICALL native_hitting(JNIEnv* env, jclass, jobject target) {
    return allowed(env, Hitting, target);
}

jboolean JNICALL native_using_wrapped(JNIEnv* env, jclass, jobject owner, jobject target, jobject operation) {
    return wrapped_allowed(env, Using, owner, target, operation);
}

jboolean JNICALL native_hitting_wrapped(JNIEnv* env, jclass, jobject owner, jobject target, jobject operation) {
    return wrapped_allowed(env, Hitting, owner, target, operation);
}

bool player_type(const std::string& name) {
    return std::find(player_chain.begin(), player_chain.end(), name) != player_chain.end();
}

bool writes_delay_after(const std::vector<class_patch::Instruction>& code, size_t start) {
    for(size_t i = start; i < code.size(); i++) {
        if(code[i].op == 0xB5 && code[i].prev == 0x07 && code[i].desc == "I" && code[i].owner == minecraft_name) {
            return true;
        }
    }

    return false;
}

bool wrapped_call(const class_patch::Instruction& ins) {
    bool shaped = (ins.op == 0xB6 || ins.op == 0xB7) && ins.owner == minecraft_name && ins.desc.rfind("(L", 0) == 0 &&
                  ins.desc.size() > kOperationTail.size() + 2 &&
                  ins.desc.compare(ins.desc.size() - kOperationTail.size(), std::string::npos, kOperationTail) == 0;

    return shaped && ins.desc.find(';') == ins.desc.size() - kOperationTail.size();
}

std::string checked_type(const std::vector<class_patch::Instruction>& code, size_t i) {
    const class_patch::Instruction& ins = code[i];

    if(wrapped_call(ins)) {
        return ins.desc.substr(2, ins.desc.size() - kOperationTail.size() - 2);
    }

    bool call = i > 0 && ins.op == 0xB6 && ins.desc == "()Z";
    bool on_field = call && code[i - 1].op == 0xB4 && code[i - 1].owner == minecraft_name && code[i - 1].desc == "L" + ins.owner + ";";

    return on_field ? ins.owner : "";
}

int check_at(const std::vector<class_patch::Instruction>& code, size_t i, const std::string& sig) {
    std::string type = checked_type(code, i);

    if(type.empty()) {
        return -1;
    }

    bool on_player = player_type(type);

    if(sig == "(Z)V" && on_player) {
        return Using;
    }

    if(sig == "()V" && !on_player && code[i].next == 0x99 && writes_delay_after(code, i)) {
        return Hitting;
    }

    return -1;
}

void scan(const jni_util::MethodInfo& method, int* found) {
    std::vector<class_patch::Instruction> code = class_patch::live_code(patcher, minecraft_class, method.id);

    for(size_t i = 0; i < code.size(); i++) {
        int check = check_at(code, i, method.sig);

        if(check >= 0) {
            sites[check] = {method.name, method.sig, code[i].owner, code[i].name, code[i].desc, wrapped_call(code[i])};
            found[check]++;
        }
    }
}

jmethodID original_of(JNIEnv* env, const Site& site) {
    jclass owner = jni_util::load_class(env, minecraft_class, site.owner);
    jmethodID id = jni_util::method_id(env, owner, site.call.c_str(), site.desc.c_str());
    jni_util::drop(env, {owner});

    return id;
}

int find_checks(JNIEnv* env) {
    int found[CheckCount] = {};

    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, minecraft_class)) {
        bool candidate = (method.sig == "(Z)V" || method.sig == "()V") && !(method.mods & jni_util::kNoBody);

        if(candidate) {
            scan(method, found);
        }
    }

    int usable = 0;

    for(int i = 0; i < CheckCount; i++) {
        originals[i] = found[i] == 1 ? original_of(env, sites[i]) : nullptr;
        sites[i] = originals[i] ? sites[i] : Site();
        usable += originals[i] ? 1 : 0;
    }

    return usable;
}

bool define_helper(JNIEnv* env) {
    helper_name = minecraft_name + "$ItemUseFix";
    jclass cls = jni_util::load_class(env, minecraft_class, helper_name);

    if(!cls) {
        class_patch::ClassWriter writer;
        uint16_t this_class = writer.class_ref(helper_name);
        uint16_t super_class = writer.class_ref("java/lang/Object");

        for(int i = 0; i < CheckCount; i++) {
            writer.add_native(kCheckNatives[i], kCheckSig);
            writer.add_native(kWrappedNatives[i], kWrappedSig);
        }

        std::vector<uint8_t> bytes = writer.finish(this_class, super_class);
        jobject loader = jni_util::class_loader(env, minecraft_class);
        cls = env->DefineClass(helper_name.c_str(), loader, reinterpret_cast<const jbyte*>(bytes.data()), static_cast<jsize>(bytes.size()));
        cls = jni_util::clear(env) ? nullptr : cls;
        jni_util::drop(env, {loader});
    }

    if(!cls) {
        return false;
    }

    JNINativeMethod natives[] = {
        {const_cast<char*>("using"), const_cast<char*>(kCheckSig), reinterpret_cast<void*>(native_using)},
        {const_cast<char*>("hitting"), const_cast<char*>(kCheckSig), reinterpret_cast<void*>(native_hitting)},
        {const_cast<char*>("using_wrapped"), const_cast<char*>(kWrappedSig), reinterpret_cast<void*>(native_using_wrapped)},
        {const_cast<char*>("hitting_wrapped"), const_cast<char*>(kWrappedSig), reinterpret_cast<void*>(native_hitting_wrapped)},
    };
    bool registered = env->RegisterNatives(cls, natives, static_cast<jint>(std::size(natives))) == JNI_OK && !jni_util::clear(env);

    if(registered) {
        helper = static_cast<jclass>(env->NewGlobalRef(cls));
    }

    env->DeleteLocalRef(cls);

    return helper != nullptr;
}

void swap_calls(std::vector<unsigned char>& result, const unsigned char* data, const class_patch::ClassInfo& info, size_t code_pos,
    size_t shift, int check, uint16_t ref) {
    std::vector<class_patch::Instruction> code = class_patch::decode_method(data, info, code_pos);

    for(size_t i = 0; i < code.size(); i++) {
        if(check_at(code, i, sites[check].sig) == check) {
            class_patch::put_instruction(result, code_pos + 14 + shift + code[i].pc, 0xB8, ref);
        }
    }
}

std::vector<unsigned char> patch_minecraft(const unsigned char* data, size_t length) {
    class_patch::ClassInfo info;
    size_t code_pos[CheckCount] = {};

    for(int i = 0; i < CheckCount; i++) {
        code_pos[i] = sites[i].method.empty() ? 0 : class_patch::find_code(data, sites[i].method, sites[i].sig, info);
    }

    if(!code_pos[Using] && !code_pos[Hitting]) {
        return {};
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t helper_ref = pool.class_ref(helper_name);
    uint16_t refs[CheckCount];

    for(int i = 0; i < CheckCount; i++) {
        bool wrapped = sites[i].wrapped;
        refs[i] = pool.method_ref(helper_ref, wrapped ? kWrappedNatives[i] : kCheckNatives[i], wrapped ? kWrappedSig : kCheckSig);
    }

    std::vector<unsigned char> result = pool.extend(data, length, info);

    for(int i = 0; i < CheckCount; i++) {
        if(code_pos[i]) {
            swap_calls(result, data, info, code_pos[i], pool.pool_size(), i, refs[i]);
        }
    }

    return result;
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(!redefined || !helper || !env->IsSameObject(redefined, minecraft_class)) {
        return;
    }

    class_patch::hand_back(jvmti, patch_minecraft(data, static_cast<size_t>(length)), new_length, new_data);
}

void learn_classes(JNIEnv* env, jobject player) {
    jclass cls = env->GetObjectClass(Game::instance().minecraft());
    minecraft_class = static_cast<jclass>(env->NewGlobalRef(cls));
    minecraft_name = jni_util::class_name(patcher, minecraft_class);
    env->DeleteLocalRef(cls);
    jclass player_class = env->GetObjectClass(player);
    player_chain = jni_util::class_chain(env, player_class);
    env->DeleteLocalRef(player_class);
}

bool ready(JNIEnv* env, jobject player) {
    if(state != State::Unknown) {
        return state == State::Ready;
    }

    state = State::Unavailable;
    patcher = class_patch::create(env, on_class_file);

    if(!patcher) {
        return false;
    }

    learn_classes(env, player);

    if(!find_checks(env)) {
        wraith_log << "[Wraith] Item Use Fix: item use checks not found" << std::endl;

        return false;
    }

    if(!define_helper(env)) {
        wraith_log << "[Wraith] Item Use Fix: helper class failed" << std::endl;

        return false;
    }

    bool ok = class_patch::retransform(env, patcher, minecraft_class);
    state = ok ? State::Ready : State::Unavailable;
    wraith_log << "[Wraith] Item Use Fix: patched using=" << sites[Using].method << " hitting=" << sites[Hitting].method << " ok=" << ok
               << std::endl;

    return ok;
}

void update(JNIEnv* env, Module& module, bool) {
    jobject player = module.enabled && state == State::Unknown ? Game::instance().local_player(env) : nullptr;

    if(player) {
        ready(env, player);
    }

    active = module.enabled && state == State::Ready;
    jni_util::drop(env, {player});
}
}
}
