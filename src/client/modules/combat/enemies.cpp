#include "enemies.h"

#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../utility/anti_bot.h"
#include "../utility/friends.h"

#include <algorithm>
#include <cmath>

namespace wraith::enemies {
namespace {
bool center_of(JNIEnv* env, jobject entity, double out[3]) {
    double min[3];
    double max[3];

    if(!player::bounds(env, entity, min, max)) {
        return false;
    }

    for(int k = 0; k < 3; k++) {
        out[k] = (min[k] + max[k]) / 2.0;
    }

    return true;
}

bool other_player(JNIEnv* env, jobject self, jobject entity) {
    return entity && !env->IsSameObject(entity, self) && player::kind_of(env, entity) == player::Kind::Player;
}

bool enemy(JNIEnv* env, jobject entity) {
    float hp = 0.0f;
    float max_hp = 0.0f;

    if(!player::health(env, entity, hp, max_hp) || hp <= 0.0f) {
        return false;
    }

    return !anti_bot::is_bot(env, entity) && !friends::is_friend(player::name(env, entity));
}

void add_player(JNIEnv* env, jobject entity, const double mine[3], Nearby& found) {
    double pos[3];
    found.players.insert(player::entity_id(env, entity));

    if(!enemy(env, entity) || !center_of(env, entity, pos)) {
        return;
    }

    double dist = std::sqrt(std::pow(pos[0] - mine[0], 2) + std::pow(pos[1] - mine[1], 2) + std::pow(pos[2] - mine[2], 2));

    found.distance = found.distance < 0.0 ? dist : std::min(found.distance, dist);
}
}

Nearby nearby(JNIEnv* env, jobject self) {
    double mine[3];
    jobject world = center_of(env, self, mine) ? player::world(env) : nullptr;
    jobjectArray list = world ? player::entities(env, world) : nullptr;
    jsize len = list ? env->GetArrayLength(list) : 0;
    Nearby found;

    for(jsize idx = 0; idx < len; idx++) {
        jobject entity = env->GetObjectArrayElement(list, idx);

        if(other_player(env, self, entity)) {
            add_player(env, entity, mine, found);
        }

        jni_util::drop(env, {entity});
    }

    jni_util::drop(env, {list, world});

    return found;
}
}
