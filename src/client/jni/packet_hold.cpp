#include "packet_hold.h"
#include "class_patch.h"
#include "game.h"
#include "jni_util.h"
#include "../core/log.h"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <string>
#include <vector>

namespace wraith::packet_hold {
namespace {
enum class State {
    Unknown,
    Ready,
    Unavailable
};

using Clock = std::chrono::steady_clock;

struct Held {
    jobject self;
    jobject first;
    jobject second;
    Clock::time_point at;
};

constexpr jint kVarargs = 0x0080;
const char* kHoldSig = "(Ljava/lang/Object;Ljava/lang/Object;Ljava/lang/Object;)Z";
const std::string kContext = "Lio/netty/channel/ChannelHandlerContext;";
const std::string kListeners = "[Lio/netty/util/concurrent/GenericFutureListener;";

State state = State::Unknown;
jvmtiEnv* patcher = nullptr;
jclass manager = nullptr;
jclass helper = nullptr;
bool gate = false;
jclass local_channel = nullptr;
jclass packet_class = nullptr;
jclass keep_in = nullptr;
jclass keep_out = nullptr;
jfieldID channel_fid = nullptr;
jmethodID send_mid = nullptr;
jmethodID read_mid = nullptr;
std::string helper_name;
std::string send_name;
std::string send_sig;
std::string read_name;
std::string read_sig;

std::mutex lock;
std::vector<Held> queues[WayCount];
unsigned holders[WayCount] = {};
bool ping_fix = false;
Watcher watcher = nullptr;
jobjectArray no_listeners = nullptr;
thread_local jobject replaying = nullptr;

bool is_local(JNIEnv* env, jobject self) {
    jobject channel = env->GetObjectField(self, channel_fid);
    bool local = channel && env->IsInstanceOf(channel, local_channel);
    jni_util::drop(env, {channel});

    return local;
}

bool is_replay(JNIEnv* env, jobject packet) {
    return replaying && env->IsSameObject(packet, replaying);
}

jboolean keep(JNIEnv* env, int way, jobject self, jobject first, jobject second, jobject packet) {
    std::lock_guard<std::mutex> guard(lock);
    jclass pass = way == Outbound ? keep_out : keep_in;

    if(!holders[way] || (ping_fix && pass && env->IsInstanceOf(packet, pass)) || is_local(env, self)) {
        return JNI_FALSE;
    }

    queues[way].push_back({env->NewGlobalRef(self), env->NewGlobalRef(first), env->NewGlobalRef(second), Clock::now()});

    return JNI_TRUE;
}

jboolean JNICALL native_hold_out(JNIEnv* env, jclass, jobject self, jobject packet, jobject listeners) {
    if(is_replay(env, packet)) {
        return JNI_FALSE;
    }

    if(watcher && watcher(env, self, packet)) {
        return JNI_TRUE;
    }

    return keep(env, Outbound, self, packet, listeners, packet);
}

void replay_packet(JNIEnv* env, int way, jobject self, jobject first, jobject second) {
    jobject previous = replaying;
    replaying = way == Outbound ? first : second;
    env->CallVoidMethod(self, way == Outbound ? send_mid : read_mid, first, second);
    jni_util::clear(env);
    replaying = previous;
}

jboolean JNICALL native_hold_in(JNIEnv* env, jclass, jobject self, jobject context, jobject packet) {
    if(is_replay(env, packet)) {
        return JNI_FALSE;
    }

    return keep(env, Inbound, self, context, packet, packet);
}

void add_holder(unsigned owner, int way) {
    std::lock_guard<std::mutex> guard(lock);
    holders[way] |= owner;
}

bool remove_holder(unsigned owner, int way) {
    std::lock_guard<std::mutex> guard(lock);
    unsigned others = holders[way] & ~owner;

    if(!others && !queues[way].empty()) {
        return false;
    }

    holders[way] = others;

    return true;
}

std::vector<Held> take(unsigned owner, int way, long min_age_ms) {
    std::lock_guard<std::mutex> guard(lock);
    std::vector<Held>& queue = queues[way];

    if(holders[way] & ~owner) {
        return {};
    }

    Clock::time_point cutoff = Clock::now() - std::chrono::milliseconds(min_age_ms);
    auto end = std::find_if(queue.begin(), queue.end(), [&](const Held& held) {
        return held.at > cutoff;
    });
    std::vector<Held> taken(queue.begin(), end);
    queue.erase(queue.begin(), end);

    return taken;
}

void let_through(JNIEnv* env, int way, const std::vector<Held>& taken, bool replay) {
    for(const Held& held : taken) {
        if(replay) {
            replay_packet(env, way, held.self, held.first, held.second);
        }

        jni_util::drop_global(env, {held.self, held.first, held.second});
    }
}

jclass manager_class(JNIEnv* env, jclass mc_cls) {
    jclass base = jni_util::load_class(env, mc_cls, "io/netty/channel/SimpleChannelInboundHandler");
    jclass found = nullptr;

    for(const jni_util::FieldInfo& field : jni_util::fields_of(jni_util::jvmti(env), mc_cls)) {
        jclass type = !found && base && field.sig.rfind("L", 0) == 0 ? jni_util::load_class(env, mc_cls, jni_util::strip_sig(field.sig.c_str())) : nullptr;
        found = type && env->IsAssignableFrom(type, base) ? static_cast<jclass>(env->NewLocalRef(type)) : found;
        jni_util::drop(env, {type});
    }

    jni_util::drop(env, {base});

    return found;
}

void learn_methods(JNIEnv* env) {
    std::vector<jni_util::MethodInfo> methods = jni_util::methods_of(patcher, manager);

    for(const jni_util::MethodInfo& method : methods) {
        size_t param = kContext.size() + 1;
        bool typed = method.sig.rfind("(" + kContext + "L", 0) == 0 && method.sig.compare(param, 6, "Ljava/") != 0 && method.sig.find(';', param) == method.sig.size() - 3;

        if(typed && !(method.mods & jni_util::kNoBody)) {
            read_name = method.name;
            read_sig = method.sig;
        }
    }

    std::string packet = read_sig.empty() ? "" : read_sig.substr(kContext.size() + 1, read_sig.size() - kContext.size() - 3);
    std::string dispatch = "(" + packet + kListeners + ")V";

    for(const jni_util::MethodInfo& method : methods) {
        bool shaped = !packet.empty() && method.sig == dispatch && !(method.mods & (kVarargs | jni_util::kNoBody));
        send_name = shaped ? method.name : send_name;
    }

    send_sig = dispatch;
    jclass type = packet.empty() ? nullptr : jni_util::load_class(env, manager, jni_util::strip_sig(packet.c_str()));
    packet_class = type ? static_cast<jclass>(env->NewGlobalRef(type)) : nullptr;
    jni_util::drop(env, {type});
    send_mid = send_name.empty() ? nullptr : jni_util::method_id(env, manager, send_name.c_str(), send_sig.c_str());
    read_mid = read_name.empty() ? nullptr : jni_util::method_id(env, manager, read_name.c_str(), read_sig.c_str());
}

bool learn(JNIEnv* env) {
    jobject minecraft = Game::instance().minecraft();
    jclass mc_cls = minecraft ? env->GetObjectClass(minecraft) : nullptr;
    jclass found = mc_cls ? manager_class(env, mc_cls) : nullptr;
    jclass local = mc_cls ? jni_util::load_class(env, mc_cls, "io/netty/channel/local/LocalChannel") : nullptr;

    if(found && local) {
        manager = static_cast<jclass>(env->NewGlobalRef(found));
        local_channel = static_cast<jclass>(env->NewGlobalRef(local));
        channel_fid = jni_util::field_of_type(env, manager, "Lio/netty/channel/Channel;");
        learn_methods(env);
    }

    jni_util::drop(env, {local, found, mc_cls});

    return channel_fid && send_mid && read_mid;
}

jclass packet_named(JNIEnv* env, jclass anchor, const std::string& name) {
    jclass cls = jni_util::load_class(env, anchor, name);

    if(cls && env->IsAssignableFrom(cls, packet_class)) {
        return cls;
    }

    jni_util::drop(env, {cls});

    return nullptr;
}

bool reply_in(JNIEnv* env, jclass handler, const std::vector<class_patch::Instruction>& code) {
    for(size_t idx = 0; idx + 2 < code.size(); idx++) {
        bool reply = code[idx].op == 0x2B && code[idx + 1].op == 0xB6 && code[idx + 1].desc == "()I" && code[idx + 2].op == 0xB7 && code[idx + 2].desc == "(I)V";
        jclass in = reply ? packet_named(env, handler, code[idx + 1].owner) : nullptr;
        jclass out = in ? packet_named(env, handler, code[idx + 2].owner) : nullptr;
        keep_in = out ? static_cast<jclass>(env->NewGlobalRef(in)) : nullptr;
        keep_out = out ? static_cast<jclass>(env->NewGlobalRef(out)) : nullptr;
        jni_util::drop(env, {in, out});

        if(keep_out) {
            return true;
        }
    }

    return false;
}

bool keep_alive_in(JNIEnv* env, jclass handler) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, handler)) {
        bool shaped = method.sig.rfind("(L", 0) == 0 && method.sig.find(';') == method.sig.size() - 3 && !(method.mods & jni_util::kNoBody);

        if(shaped && reply_in(env, handler, class_patch::live_code(patcher, handler, method.id))) {
            return true;
        }
    }

    return false;
}

bool keep_alive_from(JNIEnv* env, jclass cls) {
    for(const jni_util::FieldInfo& field : jni_util::fields_of(patcher, cls)) {
        jclass type = field.sig.rfind("L", 0) == 0 && field.sig.rfind("Ljava/", 0) != 0 ? jni_util::load_class(env, cls, jni_util::strip_sig(field.sig.c_str())) : nullptr;
        bool found = type && keep_alive_in(env, type);
        jni_util::drop(env, {type});

        if(found) {
            return true;
        }
    }

    return false;
}

void learn_keep_alive(JNIEnv* env) {
    jobject player = packet_class ? Game::instance().local_player(env) : nullptr;
    jclass cls = player ? env->GetObjectClass(player) : nullptr;
    bool found = false;

    if(cls) {
        jni_util::walk_hierarchy(env, cls, [&](jclass current) {
            found = keep_alive_from(env, current);

            return found;
        });
    }

    jni_util::drop(env, {cls, player});
}

std::vector<unsigned char> prefix_hold(const unsigned char* data, size_t length, const std::string& name, const std::string& sig, const char* native) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, name, sig, info);

    if(!code_pos) {
        return {};
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t hold_ref = pool.method_ref(pool.class_ref(helper_name), native, kHoldSig);
    std::vector<uint8_t> prefix = {
        0x2A, 0x2B, 0x2C,
        0xB8, static_cast<uint8_t>(hold_ref >> 8), static_cast<uint8_t>(hold_ref),
        0x99, 0x00, 0x04,
        0xB1,
    };

    return class_patch::insert_prefix(data, length, info, code_pos, pool, gate ? class_patch::gated(pool, helper_name, prefix) : prefix, 3);
}

std::vector<unsigned char> patch_manager(const unsigned char* data, size_t length) {
    std::vector<unsigned char> ret = prefix_hold(data, length, send_name, send_sig, "hold_out");

    if(ret.empty()) {
        return ret;
    }

    std::vector<unsigned char> both = prefix_hold(ret.data(), ret.size(), read_name, read_sig, "hold_in");

    return both.empty() ? ret : both;
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(redefined && helper && env->IsSameObject(redefined, manager)) {
        class_patch::hand_back(jvmti, patch_manager(data, static_cast<size_t>(length)), new_length, new_data);
    }
}
}

bool ready(JNIEnv* env) {
    if(state != State::Unknown) {
        return state == State::Ready;
    }

    state = State::Unavailable;
    patcher = class_patch::create(env, on_class_file);

    if(!patcher || !learn(env)) {
        wraith_log << "[Wraith] Packet hold: network manager not found manager=" << (manager != nullptr) << " channel=" << (channel_fid != nullptr)
                   << " send=" << send_name << " read=" << read_name << std::endl;

        return false;
    }

    helper_name = jni_util::class_name(patcher, manager) + "$PacketHold";
    helper = class_patch::native_helper(env, manager, helper_name, {
        {"hold_out", kHoldSig, reinterpret_cast<void*>(native_hold_out)},
        {"hold_in", kHoldSig, reinterpret_cast<void*>(native_hold_in)},
    });
    gate = class_patch::has_gate(env, helper);
    bool ok = helper && class_patch::retransform(env, patcher, manager);
    state = ok ? State::Ready : State::Unavailable;
    learn_keep_alive(env);
    wraith_log << "[Wraith] Packet hold: patched " << helper_name << " send=" << send_name << " read=" << read_name << " keep_alive=" << (keep_out != nullptr) << " ok=" << ok << std::endl;

    return ok;
}

void claim(JNIEnv* env, unsigned owner, int way, bool on, bool replay) {
    if(state != State::Ready) {
        return;
    }

    if(on) {
        class_patch::set_gate(env, helper, true);
        add_holder(owner, way);

        return;
    }

    while(!remove_holder(owner, way)) {
        let_through(env, way, take(owner, way, 0), replay);
    }

    class_patch::set_gate(env, helper, holders[Outbound] || holders[Inbound] || watcher);
}

void release_aged(JNIEnv* env, unsigned owner, int way, long min_age_ms) {
    if(state == State::Ready) {
        let_through(env, way, take(owner, way, min_age_ms), true);
    }
}

void watch_out(Watcher fn) {
    watcher = fn;
}

void dispatch(JNIEnv* env, jobject net, jobject packet) {
    if(state != State::Ready) {
        return;
    }

    if(!no_listeners) {
        jclass listener = jni_util::load_class(env, manager, "io/netty/util/concurrent/GenericFutureListener");
        jobjectArray empty = listener ? env->NewObjectArray(0, listener, nullptr) : nullptr;
        no_listeners = empty ? static_cast<jobjectArray>(env->NewGlobalRef(empty)) : nullptr;
        jni_util::clear(env);
        jni_util::drop(env, {listener, empty});
    }

    if(!keep(env, Outbound, net, packet, no_listeners, packet)) {
        replay_packet(env, Outbound, net, packet, no_listeners);
    }
}

void set_ping_fix(bool on) {
    std::lock_guard<std::mutex> guard(lock);
    ping_fix = on;
}
}
