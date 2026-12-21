#include "anti_bot.h"

#include "../module.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../../jni/tab_list.h"
#include "../../jni/world_render.h"
#include "pacer.h"

#include <cctype>
#include <cmath>
#include <string>
#include <unordered_map>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

const char* kChecks[] = {"Tab List", "Sleeping", "Always Stationary", "Invisible", "Invalid Name", "Duplicate Name", "NPC UUID"};

enum Check {
    TabList,
    Sleeping,
    Stationary,
    Invisible,
    InvalidName,
    DuplicateName,
    NpcUuid,
    CheckCount
};

Module create() {
    Module module;
    module.name = "Anti Bot";
    module.category = "Utility";
    module.description = "Stops modules from targeting bots";

    for(int idx = 0; idx < CheckCount; idx++) {
        module.settings.push_back(make_toggle(kChecks[idx], idx == TabList));
    }

    module.update = update;

    return module;
}

RegisterModule registration(create);

struct Track {
    double first[2];
    bool moved;
};

struct Verdict {
    jweak entity;
    bool bot;
};

constexpr int kTabRefreshMs = 1000;
constexpr double kMoveGap = 0.2;
constexpr double kSleepHeight = 1.0;
constexpr int kNpcVersion = 2;

bool active = false;
bool checks[CheckCount] = {};
bool tab_ok = false;
tab_list::Entries tab;
std::unordered_map<std::string, Track> tracks;
std::unordered_map<std::string, int> name_count;
Pacer tab_refresh;
jobject last_world = nullptr;
jfieldID uuid_fid = nullptr;
jmethodID version_mid = nullptr;
bool uuid_resolved = false;
jclass system_class = nullptr;
jmethodID identity_mid = nullptr;
std::unordered_multimap<jint, Verdict> verdicts;

bool valid_name(const std::string& name) {
    if(name.size() < 3 || name.size() > 16) {
        return false;
    }

    for(char ch : name) {
        bool ok = std::isalnum(static_cast<unsigned char>(ch)) || ch == '_';

        if(!ok) {
            return false;
        }
    }

    return true;
}

void resolve_uuid(JNIEnv* env, jobject entity) {
    uuid_resolved = true;
    jclass start = env->GetObjectClass(entity);

    jni_util::walk_hierarchy(env, start, [&](jclass cls) {
        uuid_fid = jni_util::field_of_type(env, cls, "Ljava/util/UUID;");

        return uuid_fid != nullptr;
    });

    jclass uuid = env->FindClass("java/util/UUID");
    version_mid = jni_util::method_id(env, uuid, "version", "()I");
    jni_util::drop(env, {start, uuid});
}

bool npc_uuid(JNIEnv* env, jobject entity) {
    if(!uuid_resolved) {
        resolve_uuid(env, entity);
    }

    jobject id = uuid_fid && version_mid ? env->GetObjectField(entity, uuid_fid) : nullptr;
    int version = id ? env->CallIntMethod(id, version_mid) : 0;
    version = jni_util::clear(env) ? 0 : version;
    jni_util::drop(env, {id});

    return version == kNpcVersion;
}

bool sleeping(JNIEnv* env, jobject entity) {
    double min[3];
    double max[3];

    return player::bounds(env, entity, min, max) && max[1] - min[1] < kSleepHeight;
}

bool flat_spot(JNIEnv* env, jobject entity, double out[2]) {
    double min[3];
    double max[3];

    if(!player::bounds(env, entity, min, max)) {
        return false;
    }

    out[0] = (min[0] + max[0]) / 2.0;
    out[1] = (min[2] + max[2]) / 2.0;

    return true;
}

void track(JNIEnv* env, jobject entity) {
    std::string name = player::name(env, entity);
    double pos[2];

    if(name.empty() || !flat_spot(env, entity, pos)) {
        return;
    }

    name_count[name]++;
    auto found = tracks.find(name);

    if(found == tracks.end()) {
        tracks[name] = {{pos[0], pos[1]}, false};
        return;
    }

    Track& seen = found->second;
    seen.moved = seen.moved || std::hypot(pos[0] - seen.first[0], pos[1] - seen.first[1]) > kMoveGap;
}

void forget_on_new_world(JNIEnv* env) {
    jobject world = player::world(env);
    bool same = world && last_world && env->IsSameObject(world, last_world);

    if(!same) {
        tracks.clear();
        jni_util::drop_global(env, {last_world});
        last_world = world ? env->NewGlobalRef(world) : nullptr;
    }

    jni_util::drop(env, {world});
}

void scan(JNIEnv* env, jobject self) {
    forget_on_new_world(env);
    name_count.clear();
    jobject world = player::world(env);
    jobjectArray list = world ? player::entities(env, world) : nullptr;
    jsize len = list ? env->GetArrayLength(list) : 0;

    for(jsize idx = 0; idx < len; idx++) {
        jobject entity = env->GetObjectArrayElement(list, idx);
        bool other = entity && !env->IsSameObject(entity, self) && player::kind_of(env, entity) == player::Kind::Player;

        if(other) {
            track(env, entity);
        }

        jni_util::drop(env, {entity});
    }

    jni_util::drop(env, {list, world});
}

void refresh_tab(JNIEnv* env) {
    if(!tab_refresh.due()) {
        return;
    }

    tab_refresh.wait(kTabRefreshMs);
    tab.clear();
    tab_ok = tab_list::entries(env, tab) && !tab.empty();
}

bool tracked_bot(const std::string& name) {
    auto found = tracks.find(name);

    if(found == tracks.end()) {
        return false;
    }

    return checks[Stationary] && !found->second.moved;
}

bool name_bot(const std::string& name) {
    if(checks[TabList] && tab_ok && !tab.count(name)) {
        return true;
    }

    if(checks[InvalidName] && !valid_name(name)) {
        return true;
    }

    auto count = name_count.find(name);

    return checks[DuplicateName] && count != name_count.end() && count->second > 1;
}

jint identity_of(JNIEnv* env, jobject entity) {
    if(!identity_mid) {
        jclass cls = env->FindClass("java/lang/System");
        system_class = cls ? static_cast<jclass>(env->NewGlobalRef(cls)) : nullptr;
        identity_mid = cls ? env->GetStaticMethodID(cls, "identityHashCode", "(Ljava/lang/Object;)I") : nullptr;
        jni_util::clear(env);
        jni_util::drop(env, {cls});
    }

    jint identity = identity_mid ? env->CallStaticIntMethod(system_class, identity_mid, entity) : 0;

    return jni_util::clear(env) ? 0 : identity;
}

bool judge(JNIEnv* env, jobject entity) {
    jobject self = Game::instance().local_player(env);
    bool own = self && env->IsSameObject(entity, self);
    jni_util::drop(env, {self});

    if(own || player::kind_of(env, entity) != player::Kind::Player) {
        return false;
    }

    if(checks[Invisible] && player::invisible(env, entity)) {
        return true;
    }

    if(checks[Sleeping] && sleeping(env, entity)) {
        return true;
    }

    if(checks[NpcUuid] && npc_uuid(env, entity)) {
        return true;
    }

    std::string name = player::name(env, entity);

    return name_bot(name) || tracked_bot(name);
}

void forget_verdicts(JNIEnv* env) {
    for(const auto& entry : verdicts) {
        env->DeleteWeakGlobalRef(entry.second.entity);
    }

    verdicts.clear();
}

void update(JNIEnv* env, Module& module, bool) {
    world_render::frame_start(env, forget_verdicts);
    jobject self = module.enabled ? Game::instance().local_player(env) : nullptr;
    active = self != nullptr;

    for(int idx = 0; idx < CheckCount; idx++) {
        checks[idx] = module.setting(kChecks[idx])->bool_val;
    }

    if(active) {
        refresh_tab(env);
        scan(env, self);
    }

    forget_verdicts(env);
    jni_util::drop(env, {self});
}
}

bool anti_bot::is_bot(JNIEnv* env, jobject entity) {
    if(!active || !entity) {
        return false;
    }

    jint identity = identity_of(env, entity);
    auto range = verdicts.equal_range(identity);

    for(auto it = range.first; it != range.second; it++) {
        if(env->IsSameObject(it->second.entity, entity)) {
            return it->second.bot;
        }
    }

    bool bot = judge(env, entity);
    verdicts.insert({identity, {env->NewWeakGlobalRef(entity), bot}});

    return bot;
}
}
