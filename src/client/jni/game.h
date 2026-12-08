#pragma once

#include <jni.h>

namespace wraith {
class Game {
public:
    static Game& instance();

    bool try_init();
    void release();
    JNIEnv* env();
    jobject local_player(JNIEnv* env);
    jobject current_screen(JNIEnv* env);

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
};
}
