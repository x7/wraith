#pragma once

#include <jni.h>
#include <map>
#include <set>
#include <string>

#include "../platform/keys.h"

namespace wraith {
class Input {
public:
    static Input& instance();

    void update(Display* x_display, Window window);
    void reset();

    bool key_down(KeySym key) const;
    bool key_just_pressed(KeySym key) const;
    bool keys_moved() const;
    bool raw_mouse_clicked(int button) const;
    bool raw_mouse_down(int button) const;
    jobject keybind(const std::string& description) const;
    void click_keybind(JNIEnv* env, jobject binding);
    void set_keybind_down(JNIEnv* env, jobject binding, bool down);
    bool keybind_held(JNIEnv* env, jobject binding);
    bool held(JNIEnv* env, const std::string& description);
    bool pressed(JNIEnv* env, const std::string& description) const;
    void release_keybind(JNIEnv* env, const std::string& description);
    void hold_up(const std::string& description, bool on);
    bool is_held_up(const std::string& description) const;
    void clear_presses(JNIEnv* env, jobject binding);

    bool can_click_keybinds() const {
        return on_tick || keybind_press_time_fid;
    }

    int last_key_pressed() const {
        return last_pressed_keysym;
    }

    void set_game_focused(bool focused);
    bool system_cursor_hidden(JNIEnv* env);

private:
    enum class ScreenState {
        Empty,
        Ours,
        Foreign
    };

    Input() = default;

    Display* display = nullptr;
    char current_keys[32] = {};
    char previous_keys[32] = {};
    int last_pressed_keysym = 0;
    bool rshift_grabbed = false;
    bool esc_grabbed = false;
    bool game_focused = true;
    std::set<std::string> held_up;

    bool mouse_left_held = false;
    bool mouse_right_held = false;
    bool raw_down[3] = {};
    bool previous_raw_down[3] = {};

    bool closing_phase = false;
    int close_frames = 0;
    int leak_guard_frames = 0;
    bool screen_was_open = false;

    bool jni_initialized = false;
    bool screen_ready = false;
    jclass mouse_class = nullptr;
    jmethodID set_grabbed = nullptr;
    jmethodID get_dwheel = nullptr;
    jmethodID is_grabbed = nullptr;
    jmethodID is_button_down = nullptr;
    jclass keyboard_class = nullptr;
    jmethodID is_key_down = nullptr;
    jclass keybind_class = nullptr;
    jmethodID unpress_all = nullptr;
    jmethodID set_key_state = nullptr;
    jmethodID on_tick = nullptr;

    jfieldID in_game_focus_fid = nullptr;
    jfieldID movement_input_fid = nullptr;
    jfieldID input_forward_fid = nullptr;
    jfieldID input_strafe_fid = nullptr;
    jfieldID living_forward_fid = nullptr;
    jfieldID living_strafe_fid = nullptr;
    jmethodID display_screen = nullptr;
    jobject dummy_screen = nullptr;
    jobject previous_screen = nullptr;
    jfieldID behind_fid = nullptr;
    std::map<std::string, jobject> keybinds;
    jfieldID keybind_pressed_fid = nullptr;
    jfieldID keybind_code_fid = nullptr;
    jfieldID keybind_press_time_fid = nullptr;

    bool check(const char* keymap, KeySym key) const;
    void grab(KeySym key, bool& grabbed, bool wanted);
    void init_jni(JNIEnv* env);
    ScreenState screen_state(JNIEnv* env);
    void set_screen(JNIEnv* env, jobject screen);
    void restore_screen(JNIEnv* env);
    bool out_of_world(JNIEnv* env);
    void set_in_game_focus(JNIEnv* env, bool focused);
    void set_mouse_grabbed(JNIEnv* env, bool grabbed);
};
}
