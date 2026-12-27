#pragma once

#include <jni.h>

namespace wraith {
enum class Hit {
    Miss,
    Block,
    Entity,
    Unknown
};

class Game {
public:
    static Game& instance();

    bool try_init();
    void release();
    JNIEnv* env();
    jobject local_player(JNIEnv* env);
    bool in_world(JNIEnv* env);
    jobject current_screen(JNIEnv* env);
    jobject mouse_over(JNIEnv* env);
    Hit hit_of(JNIEnv* env, jobject mouse_over);
    jobject hit_entity(JNIEnv* env, jobject mouse_over);
    jobject looked_at(JNIEnv* env, Hit& hit);

    bool is_ready() const {
        return ready;
    }

    jobject minecraft() const {
        return minecraft_instance;
    }

    jfieldID player_fid = nullptr;
    jfieldID screen_fid = nullptr;

private:
    Game() = default;

    JavaVM* jvm = nullptr;
    jobject minecraft_instance = nullptr;
    bool ready = false;
    int attempts = 0;
    bool hit_resolved = false;
    jfieldID mouse_over_fid = nullptr;
    jfieldID hit_type_fid = nullptr;
    jfieldID hit_entity_fid = nullptr;
    jmethodID ordinal_mid = nullptr;

    void resolve_hit(JNIEnv* env);
};
}
