#include "packet_hold.h"
#include "class_patch.h"
#include "game.h"
#include "jni_util.h"
#include "../core/log.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace wraith::packet_hold {
namespace {
enum class State {
    Unknown,
    Ready,
    Unavailable
};

struct Lane {
    bool live = false;
    std::vector<jint> removed;
};

struct Held {
    jobject self;
    jobject first;
    jobject second;
    Clock::time_point at;
    Lane lane;
};

struct EntityPacket {
    jclass type;
    jmethodID getter;
    jfieldID field;
};

constexpr jint kVarargs = 0x0080;
constexpr double kVelocityScale = 8000.0;
constexpr int kNoEntity = -1;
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
jclass knockback_packet = nullptr;
jmethodID knockback_entity = nullptr;
jclass teleport_packet = nullptr;
jclass sound_packet = nullptr;
jclass removal_packet = nullptr;
jmethodID removed_entities = nullptr;
std::vector<EntityPacket> entity_packets;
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
std::map<unsigned, Clock::time_point> holders[WayCount];
bool draining[WayCount] = {};
std::set<int> live_players;
Clock::time_point last_released[WayCount];
bool ping_fix = false;
Watcher watcher = nullptr;
std::atomic<KnockbackWatcher> knockback_watcher{nullptr};
std::atomic<TeleportWatcher> teleport_watcher{nullptr};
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

Clock::time_point cutoff(int way, bool live) {
    Clock::time_point earliest = Clock::time_point::max();

    for(const auto& [owner, held_from] : holders[way]) {
        earliest = live && owner == kKnockbackDelay ? earliest : std::min(earliest, held_from);
    }

    return earliest;
}

bool must_wait(int way, bool live) {
    Clock::time_point never = Clock::time_point::max();
    Clock::time_point ends[] = {cutoff(way, false), cutoff(way, true)};

    return draining[way] || ends[live] != never || std::any_of(queues[way].begin(), queues[way].end(), [&](const Held& held) {
        return held.at < ends[held.lane.live];
    });
}

jboolean keep(JNIEnv* env, int way, jobject self, jobject first, jobject second, jobject packet, const Lane& lane = {}) {
    std::lock_guard<std::mutex> guard(lock);
    jclass pass = way == Outbound ? keep_out : keep_in;

    if(!must_wait(way, lane.live) || (ping_fix && pass && env->IsInstanceOf(packet, pass)) || is_local(env, self)) {
        return JNI_FALSE;
    }

    queues[way].push_back({env->NewGlobalRef(self), env->NewGlobalRef(first), env->NewGlobalRef(second), Clock::now(), lane});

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

int entity_of(JNIEnv* env, jobject packet) {
    for(const EntityPacket& known : entity_packets) {
        if(env->IsInstanceOf(packet, known.type)) {
            return known.getter ? env->CallIntMethod(packet, known.getter) : env->GetIntField(packet, known.field);
        }
    }

    return kNoEntity;
}

std::vector<jint> removed_by(JNIEnv* env, jobject packet) {
    if(!removed_entities || !env->IsInstanceOf(packet, removal_packet)) {
        return {};
    }

    jintArray list = static_cast<jintArray>(env->CallObjectMethod(packet, removed_entities));
    std::vector<jint> ids(list ? env->GetArrayLength(list) : 0);

    if(!ids.empty()) {
        env->GetIntArrayRegion(list, 0, static_cast<jsize>(ids.size()), ids.data());
    }

    jni_util::drop(env, {list});

    return ids;
}

void forget(std::set<int>& players, const std::vector<jint>& removed) {
    for(jint id : removed) {
        players.erase(id);
    }
}

Lane lane_of(JNIEnv* env, jobject packet) {
    Lane lane;
    lane.removed = removed_by(env, packet);
    int entity = entity_of(env, packet);
    bool sound = sound_packet && env->IsInstanceOf(packet, sound_packet);
    std::lock_guard<std::mutex> guard(lock);
    forget(live_players, lane.removed);
    lane.live = live_players.count(entity) || (sound && !live_players.empty());

    return lane;
}

jboolean JNICALL native_hold_in(JNIEnv* env, jclass, jobject self, jobject context, jobject packet) {
    if(is_replay(env, packet)) {
        return JNI_FALSE;
    }

    KnockbackWatcher on_knockback = knockback_watcher;

    if(on_knockback && knockback_entity && env->IsInstanceOf(packet, knockback_packet)) {
        on_knockback(env, env->CallIntMethod(packet, knockback_entity));
    }

    TeleportWatcher on_teleport = teleport_watcher;

    if(on_teleport && teleport_packet && env->IsInstanceOf(packet, teleport_packet)) {
        on_teleport();
        std::lock_guard<std::mutex> guard(lock);
        live_players.clear();
    }

    return keep(env, Inbound, self, context, packet, packet, on_knockback ? lane_of(env, packet) : Lane());
}

std::vector<Held> take_ready(int way) {
    std::lock_guard<std::mutex> guard(lock);
    std::vector<Held>& queue = queues[way];
    Clock::time_point ends[] = {cutoff(way, false), cutoff(way, true)};
    auto end = std::stable_partition(queue.begin(), queue.end(), [&](const Held& held) {
        return held.at < ends[held.lane.live];
    });
    std::vector<Held> ready(queue.begin(), end);
    queue.erase(queue.begin(), end);
    draining[way] = !ready.empty();

    for(const Held& held : ready) {
        last_released[way] = held.lane.live ? last_released[way] : held.at;
    }

    return ready;
}

void let_through(JNIEnv* env, int way, const std::vector<Held>& taken, bool replay) {
    for(const Held& held : taken) {
        if(replay) {
            replay_packet(env, way, held.self, held.first, held.second);
        }

        jni_util::drop_global(env, {held.self, held.first, held.second});
    }
}

void drain(JNIEnv* env, int way, bool replay) {
    std::vector<Held> ready = take_ready(way);

    while(!ready.empty()) {
        let_through(env, way, ready, replay);
        ready = take_ready(way);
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

bool handles_packet(const jni_util::MethodInfo& method) {
    return method.sig.rfind("(L", 0) == 0 && method.sig.find(';') == method.sig.size() - 3 && !(method.mods & jni_util::kNoBody);
}

bool keep_alive_in(JNIEnv* env, jclass handler) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, handler)) {
        if(handles_packet(method) && reply_in(env, handler, class_patch::live_code(patcher, handler, method.id))) {
            return true;
        }
    }

    return false;
}

bool scales_velocity(const std::vector<class_patch::Instruction>& code) {
    return std::count_if(code.begin(), code.end(), [](const class_patch::Instruction& ins) {
        return ins.op == 0x14 && ins.number == kVelocityScale;
    }) == 3;
}

bool answers_position(const std::vector<class_patch::Instruction>& code) {
    return std::any_of(code.begin(), code.end(), [](const class_patch::Instruction& ins) {
        return ins.op == 0xB7 && ins.name == "<init>" && ins.desc.find("DDDFFZ)V") != std::string::npos;
    });
}

void learn_knockback(JNIEnv* env, jclass type, const std::string& packet, const std::vector<class_patch::Instruction>& code) {
    auto entity_getter = std::find_if(code.begin(), code.end(), [&](const class_patch::Instruction& ins) {
        return ins.op == 0xB6 && ins.owner == packet && ins.desc == "()I";
    });

    if(entity_getter != code.end()) {
        knockback_packet = static_cast<jclass>(env->NewGlobalRef(type));
        knockback_entity = jni_util::method_id(env, type, entity_getter->name.c_str(), "()I");
    }
}

std::string looked_up_by(const std::vector<class_patch::Instruction>& code, const std::string& packet, const std::string& entity) {
    std::string getter;
    int found = 0;

    for(size_t idx = 0; idx + 1 < code.size(); idx++) {
        bool lookup = code[idx].op == 0xB6 && code[idx].owner == packet && code[idx].desc == "()I" && code[idx + 1].op == 0xB6 && code[idx + 1].desc == "(I)" + entity;
        getter = lookup ? code[idx].name : getter;
        found += lookup;
    }

    return found == 1 ? getter : "";
}

std::string getter_of(const std::vector<class_patch::Instruction>& code, const std::string& packet, const std::string& returned) {
    auto getter = std::find_if(code.begin(), code.end(), [&](const class_patch::Instruction& ins) {
        return ins.op == 0xB6 && ins.owner == packet && ins.desc.substr(ins.desc.find(')') + 1) == returned;
    });

    return getter == code.end() ? "" : getter->name;
}

bool plays_sound(const std::vector<class_patch::Instruction>& code) {
    return std::any_of(code.begin(), code.end(), [](const class_patch::Instruction& ins) {
        return ins.op == 0xB6 && ins.desc == "(DDDLjava/lang/String;FFZ)V";
    });
}

void learn_live(JNIEnv* env, jclass type, const std::string& packet, const std::string& entity, const std::vector<class_patch::Instruction>& code) {
    std::string getter = looked_up_by(code, packet, entity);
    std::vector<jfieldID> numbers = getter.empty() && !getter_of(code, packet, entity).empty() ? jni_util::fields_of_type(env, type, "I") : std::vector<jfieldID>();
    std::string removed = getter_of(code, packet, "[I");
    bool removes_entity = std::any_of(code.begin(), code.end(), [&](const class_patch::Instruction& ins) {
        return ins.op == 0xB6 && ins.desc == "(I)" + entity;
    });

    if(!getter.empty() || numbers.size() == 1) {
        jmethodID method = getter.empty() ? nullptr : jni_util::method_id(env, type, getter.c_str(), "()I");
        entity_packets.push_back({static_cast<jclass>(env->NewGlobalRef(type)), method, method ? nullptr : numbers.front()});
    }

    if(plays_sound(code) && !getter_of(code, packet, "Ljava/lang/String;").empty()) {
        sound_packet = static_cast<jclass>(env->NewGlobalRef(type));
    }

    if(!removed.empty() && removes_entity) {
        removal_packet = static_cast<jclass>(env->NewGlobalRef(type));
        removed_entities = jni_util::method_id(env, type, removed.c_str(), "()[I");
    }
}

void learn_packets(JNIEnv* env, jclass handler, const std::string& entity) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, handler)) {
        std::string packet = handles_packet(method) ? method.sig.substr(2, method.sig.size() - 5) : "";
        jclass type = packet.empty() ? nullptr : packet_named(env, handler, packet);
        std::vector<class_patch::Instruction> code = type ? class_patch::live_code(patcher, handler, method.id) : std::vector<class_patch::Instruction>();

        if(type) {
            learn_live(env, type, packet, entity, code);
        }

        if(scales_velocity(code)) {
            learn_knockback(env, type, packet, code);
        }

        if(answers_position(code)) {
            teleport_packet = static_cast<jclass>(env->NewGlobalRef(type));
        }

        jni_util::drop(env, {type});
    }
}

bool keep_alive_from(JNIEnv* env, jclass cls, const std::string& entity) {
    for(const jni_util::FieldInfo& field : jni_util::fields_of(patcher, cls)) {
        jclass type = field.sig.rfind("L", 0) == 0 && field.sig.rfind("Ljava/", 0) != 0 ? jni_util::load_class(env, cls, jni_util::strip_sig(field.sig.c_str())) : nullptr;
        bool found = type && keep_alive_in(env, type);

        if(found) {
            learn_packets(env, type, entity);
        }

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
    jclass base = player ? jni_util::base_class(env, player) : nullptr;
    std::string entity = base ? "L" + jni_util::class_name(patcher, base) + ";" : "";
    bool found = false;

    if(cls) {
        jni_util::walk_hierarchy(env, cls, [&](jclass current) {
            found = keep_alive_from(env, current, entity);

            return found;
        });
    }

    jni_util::drop(env, {base, cls, player});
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

void refresh_gate(JNIEnv* env) {
    std::lock_guard<std::mutex> guard(lock);
    bool holding = !holders[Outbound].empty() || !holders[Inbound].empty();
    class_patch::set_gate(env, helper, holding || watcher || knockback_watcher);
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
    learn_keep_alive(env);
    bool ok = helper && class_patch::retransform(env, patcher, manager);
    state = ok ? State::Ready : State::Unavailable;
    wraith_log << "[Wraith] Packet hold: patched " << helper_name << " send=" << send_name << " read=" << read_name << " keep_alive=" << (keep_out != nullptr) << " knockback=" << (knockback_entity != nullptr) << " teleport=" << (teleport_packet != nullptr) << " entity=" << entity_packets.size() << " sound=" << (sound_packet != nullptr) << " removal=" << (removed_entities != nullptr) << " ok=" << ok << std::endl;

    return ok;
}

void claim(JNIEnv* env, unsigned owner, int way, bool on, bool replay) {
    if(state != State::Ready) {
        return;
    }

    if(on) {
        class_patch::set_gate(env, helper, true);
        std::lock_guard<std::mutex> guard(lock);
        holders[way].emplace(owner, Clock::now());

        return;
    }

    {
        std::lock_guard<std::mutex> guard(lock);
        holders[way].erase(owner);
    }

    drain(env, way, replay);
    refresh_gate(env);
}

void release_aged(JNIEnv* env, unsigned owner, int way, long min_age_ms) {
    if(state != State::Ready) {
        return;
    }

    {
        std::lock_guard<std::mutex> guard(lock);
        auto holder = holders[way].find(owner);

        if(holder != holders[way].end()) {
            holder->second = std::max(holder->second, Clock::now() - std::chrono::milliseconds(min_age_ms));
        }
    }

    drain(env, way, true);
}

bool released_since(int way, Clock::time_point at) {
    std::lock_guard<std::mutex> guard(lock);

    return last_released[way] >= at;
}

void watch_out(Watcher fn) {
    watcher = fn;
}

void watch_knockback(JNIEnv* env, KnockbackWatcher on_knockback, TeleportWatcher on_teleport) {
    if(state != State::Ready || knockback_watcher == on_knockback) {
        return;
    }

    teleport_watcher = on_teleport;
    knockback_watcher = on_knockback;
    refresh_gate(env);
}

void keep_live(std::set<int> players) {
    std::lock_guard<std::mutex> guard(lock);

    if(draining[Inbound] || holders[Inbound].count(kKnockbackDelay)) {
        return;
    }

    for(const Held& held : queues[Inbound]) {
        forget(players, held.lane.removed);
    }

    live_players = std::move(players);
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
