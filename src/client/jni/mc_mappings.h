#pragma once

#include <deque>
#include <jni.h>
#include <jvmti.h>
#include <mutex>
#include <string>
#include <vector>

#include "jni_util.h"

namespace wraith {
struct Names {
    const char* mcp = nullptr;
    const char* srg = nullptr;
    const char* oneclient = nullptr;
    const char* cheatbreaker_1_7_10 = nullptr;
    const char* cheatbreaker_1_8_9 = nullptr;
    const char* laby_1_7_10 = nullptr;
    const char* fabric_1_7_10 = nullptr;
    const char* fabric_1_8_9 = nullptr;
    const char* vanilla_1_7_10 = nullptr;
    const char* vanilla_1_8_9 = nullptr;
};

std::vector<const char*> name_candidates(const Names& names);

struct McNames {
    const char* minecraft_class = nullptr;
    const char* screen_class = nullptr;
    const char* settings_class = nullptr;
    const char* keybind_class = nullptr;
    const char* entity_class = nullptr;
    const char* living_class = nullptr;
    const char* player_class = nullptr;
    const char* movement_input_class = nullptr;

    const char* get_minecraft_name = nullptr;
    const char* get_minecraft_sig = nullptr;
    const char* minecraft_field = nullptr;
    const char* minecraft_sig = nullptr;
    const char* player_field = nullptr;
    const char* player_sig = nullptr;
    const char* settings_field = nullptr;
    const char* settings_sig = nullptr;
    const char* screen_field = nullptr;
    const char* screen_sig = nullptr;
    const char* in_game_focus_field = nullptr;
    const char* display_screen_name = nullptr;
    const char* display_screen_sig = nullptr;

    const char* screen_minecraft_field = nullptr;
    const char* screen_minecraft_sig = nullptr;
    const char* draw_screen_name = nullptr;
    const char* pause_game_name = nullptr;
    const char* key_typed_name = nullptr;
    const char* handle_keyboard_name = nullptr;
    const char* handle_input_name = nullptr;
    const char* handle_mouse_name = nullptr;

    const char* keybind_description_field = nullptr;
    const char* keybind_pressed_field = nullptr;
    const char* set_key_state_name = nullptr;
    const char* unpress_all_name = nullptr;
    const char* keybind_code_field = nullptr;
    const char* keybind_press_time_field = nullptr;
    const char* on_tick_name = nullptr;

    const char* left_click_counter_field = nullptr;
    const char* right_click_delay_field = nullptr;
    const char* object_mouse_over_field = nullptr;
    const char* object_mouse_over_sig = nullptr;
    const char* hit_type_field = nullptr;
    const char* hit_type_sig = nullptr;

    const char* motion_x_field = nullptr;
    const char* motion_z_field = nullptr;
    const char* on_ground_field = nullptr;
    const char* against_wall_field = nullptr;
    const char* hurt_time_field = nullptr;
    const char* jump_ticks_field = nullptr;
    const char* potion_map_field = nullptr;
    const char* potion_map_sig = nullptr;

    const char* living_forward_field = nullptr;
    const char* living_strafe_field = nullptr;
    const char* movement_input_field = nullptr;
    const char* movement_input_sig = nullptr;
    const char* input_forward_field = nullptr;
    const char* input_strafe_field = nullptr;

    static McNames& instance();

    void detect(JNIEnv* env);

    bool is_ready() const {
        return ready;
    }

    jclass find_class(JNIEnv* env, const char* name);

private:
    McNames() = default;

    bool ready = false;
    jobject classloader = nullptr;
    std::mutex detect_mutex;
    std::mutex strings_mutex;
    std::deque<std::string> strings;

    const char* store(const std::string& text);
    jclass load_from_game(JNIEnv* env, const char* name);
    bool detect_player(JNIEnv* env, jvmtiEnv* jvmti, const jni_util::FieldInfo& field);
    void detect_crosshair(JNIEnv* env, jvmtiEnv* jvmti, const jni_util::FieldInfo& field);
};
}
