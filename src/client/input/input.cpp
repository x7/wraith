#include "input.h"
#include "../config/config_manager.h"
#include "../core/log.h"
#include "../gui/gui.h"
#include "../hooks/gl_util.h"
#include "../jni/game.h"
#include "../jni/jni_util.h"
#include "../jni/mc_mappings.h"
#include "../modules/module.h"

#include <imgui.h>
#ifndef __APPLE__
#include <X11/Xutil.h>
#endif
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace wraith {
namespace {
using ScrollCallback = void (*)(void*, double, double);
using SetScrollCallback = ScrollCallback (*)(void*, ScrollCallback);
using GetCurrentContext = void* (*)();
using WindowShouldClose = int (*)(void*);
using SetInputMode = void (*)(void*, int, int);

constexpr int kGlfwCursorMode = 0x00033001;
constexpr int kGlfwCursorNormal = 0x00034001;
constexpr int kGlfwCursorDisabled = 0x00034003;
constexpr const char* kScreenClassName = "WraithScreen";

#ifndef __APPLE__
const unsigned int kLockMasks[] = {0, LockMask, Mod2Mask, LockMask | Mod2Mask};
#endif
const KeySym kUnbindableKeys[] = {NoSymbol, XK_Shift_L, XK_Control_L, XK_Control_R, XK_Alt_L, XK_Alt_R, XK_Super_L, XK_Super_R};
const char* const kMovementKeys[] = {"key.forward", "key.back", "key.left", "key.right", "key.jump", "key.sneak"};

const std::map<KeySym, ImGuiKey> kImguiKeys = {
    {XK_BackSpace, ImGuiKey_Backspace},
    {XK_Delete, ImGuiKey_Delete},
    {XK_Return, ImGuiKey_Enter},
    {XK_Tab, ImGuiKey_Tab},
    {XK_Escape, ImGuiKey_Escape},
    {XK_Left, ImGuiKey_LeftArrow},
    {XK_Right, ImGuiKey_RightArrow},
    {XK_Up, ImGuiKey_UpArrow},
    {XK_Down, ImGuiKey_DownArrow},
    {XK_Home, ImGuiKey_Home},
    {XK_End, ImGuiKey_End},
};

struct GlfwApi {
    bool resolved = false;
    SetScrollCallback set_scroll_callback = nullptr;
    GetCurrentContext current_context = nullptr;
    WindowShouldClose should_close = nullptr;
    SetInputMode set_input_mode = nullptr;
};

GlfwApi glfw_api;
std::mutex scroll_mutex;
double pending_scroll = 0.0;
ScrollCallback original_scroll_callback = nullptr;
void* scroll_window = nullptr;
#ifndef __APPLE__
bool grab_failed = false;

int on_grab_error(Display*, XErrorEvent*) {
    grab_failed = true;

    return 0;
}

KeySym lookup_keysym(Display* display, Window window, int keycode, unsigned int state, char* text, int text_size, int* text_length) {
    XKeyEvent event = {};
    event.type = KeyPress;
    event.display = display;
    event.window = window ? window : DefaultRootWindow(display);
    event.keycode = keycode;
    event.state = state;

    KeySym key = NoSymbol;
    int length = XLookupString(&event, text, text_size, &key, nullptr);

    if(text_length) {
        *text_length = length;
    }

    return key;
}

Bool is_scroll_event(Display*, XEvent* event, XPointer) {
    bool is_wheel = event->type == ButtonPress && (event->xbutton.button == 4 || event->xbutton.button == 5);

    return is_wheel ? True : False;
}

#else
KeySym lookup_keysym(Display*, Window, int code, unsigned int state, char* text, int size, int* length) {
    KeySym key = native::keysym(code, state != 0);
    int count = key >= 32 && key < 127 && size > 0 ? 1 : 0;
    if(count) {
        text[0] = static_cast<char>(key);
    }
    if(length) {
        *length = count;
    }
    return key;
}
constexpr unsigned int ShiftMask = 1;
constexpr unsigned int Button1Mask = 1, Button2Mask = 2, Button3Mask = 4;
#endif

const GlfwApi& glfw() {
    if(glfw_api.resolved) {
        return glfw_api;
    }

#ifdef __APPLE__
    std::vector<void*> handles = gl_util::loaded_libraries({"libglfw.dylib", "libglfw.3.dylib"}, {"glfw"});
#else
    std::vector<void*> handles = gl_util::loaded_libraries({"libglfw.so", "libglfw.so.3"}, {"libglfw.so"});
#endif
    void* handle = handles.empty() ? RTLD_DEFAULT : handles.front();
    glfw_api.resolved = true;
    glfw_api.set_scroll_callback = reinterpret_cast<SetScrollCallback>(dlsym(handle, "glfwSetScrollCallback"));
    glfw_api.current_context = reinterpret_cast<GetCurrentContext>(dlsym(handle, "glfwGetCurrentContext"));
    glfw_api.should_close = reinterpret_cast<WindowShouldClose>(dlsym(handle, "glfwWindowShouldClose"));
    glfw_api.set_input_mode = reinterpret_cast<SetInputMode>(dlsym(handle, "glfwSetInputMode"));

    return glfw_api;
}

void on_glfw_scroll(void* window, double x_offset, double y_offset) {
    if(Gui::instance().is_visible()) {
        std::lock_guard<std::mutex> lock(scroll_mutex);
        pending_scroll += y_offset;

        return;
    }

    if(original_scroll_callback) {
        original_scroll_callback(window, x_offset, y_offset);
    }
}

void restore_scroll() {
    if(!scroll_window || !glfw_api.set_scroll_callback) {
        return;
    }

    glfw_api.set_scroll_callback(scroll_window, original_scroll_callback);
    scroll_window = nullptr;
    original_scroll_callback = nullptr;
}

void drain_lwjgl_queue(JNIEnv* env, const char* class_name) {
    jclass queue = McNames::instance().find_class(env, class_name);
    jmethodID next = queue ? env->GetStaticMethodID(queue, "next", "()Z") : nullptr;

    if(jni_util::clear(env) || !next) {
        jni_util::drop(env, {queue});

        return;
    }

    while(env->CallStaticBooleanMethod(queue, next) && !jni_util::clear(env)) {
    }

    env->DeleteLocalRef(queue);
    jni_util::clear(env);
}

void drain_lwjgl_events(JNIEnv* env) {
    drain_lwjgl_queue(env, "org/lwjgl/input/Keyboard");
    drain_lwjgl_queue(env, "org/lwjgl/input/Mouse");
}

void zero_float(JNIEnv* env, jobject owner, jfieldID fid) {
    if(owner && fid) {
        env->SetFloatField(owner, fid, 0.0f);
    }
}

void put_u2(std::vector<uint8_t>& out, uint16_t value) {
    out.push_back(static_cast<uint8_t>(value >> 8));
    out.push_back(static_cast<uint8_t>(value & 0xFF));
}

void put_u4(std::vector<uint8_t>& out, uint32_t value) {
    put_u2(out, static_cast<uint16_t>(value >> 16));
    put_u2(out, static_cast<uint16_t>(value & 0xFFFF));
}

class ClassWriter {
public:
    uint16_t utf8(const std::string& text) {
        pool.push_back(0x01);
        put_u2(pool, static_cast<uint16_t>(text.size()));
        pool.insert(pool.end(), text.begin(), text.end());

        return pool_count++;
    }

    uint16_t class_ref(const std::string& name) {
        uint16_t name_id = utf8(name);
        pool.push_back(0x07);
        put_u2(pool, name_id);

        return pool_count++;
    }

    uint16_t method_ref(uint16_t owner, const std::string& name, const std::string& desc) {
        uint16_t name_id = utf8(name);
        uint16_t desc_id = utf8(desc);
        pool.push_back(0x0C);
        put_u2(pool, name_id);
        put_u2(pool, desc_id);
        uint16_t name_and_type = pool_count++;

        pool.push_back(0x0A);
        put_u2(pool, owner);
        put_u2(pool, name_and_type);

        return pool_count++;
    }

    void add_method(
        const std::string& name, const std::string& desc, uint16_t max_stack, uint16_t max_locals, const std::vector<uint8_t>& code) {
        put_u2(methods, 0x0001);
        put_u2(methods, utf8(name));
        put_u2(methods, utf8(desc));
        put_u2(methods, 1);
        put_u2(methods, utf8("Code"));
        put_u4(methods, static_cast<uint32_t>(12 + code.size()));
        put_u2(methods, max_stack);
        put_u2(methods, max_locals);
        put_u4(methods, static_cast<uint32_t>(code.size()));
        methods.insert(methods.end(), code.begin(), code.end());
        put_u2(methods, 0);
        put_u2(methods, 0);
        method_count++;
    }

    std::vector<uint8_t> finish(uint16_t this_class, uint16_t super_class) {
        std::vector<uint8_t> bytes;
        put_u4(bytes, 0xCAFEBABE);
        put_u4(bytes, 0x00000034);
        put_u2(bytes, pool_count);
        bytes.insert(bytes.end(), pool.begin(), pool.end());
        put_u2(bytes, 0x0021);
        put_u2(bytes, this_class);
        put_u2(bytes, super_class);
        put_u2(bytes, 0);
        put_u2(bytes, 0);
        put_u2(bytes, method_count);
        bytes.insert(bytes.end(), methods.begin(), methods.end());
        put_u2(bytes, 0);

        return bytes;
    }

private:
    std::vector<uint8_t> pool;
    std::vector<uint8_t> methods;
    uint16_t pool_count = 1;
    uint16_t method_count = 0;
};
}

Input& Input::instance() {
    static Input instance;

    return instance;
}

void Input::update(Display* x_display, Window window) {
    Game& game = Game::instance();
    Gui& gui = Gui::instance();
    ConfigManager& config = ConfigManager::instance();
    display = x_display;
    std::memcpy(previous_keys, current_keys, sizeof(current_keys));
#ifdef __APPLE__
    native::query_keys(current_keys);
#else
    XQueryKeymap(x_display, current_keys);
#endif
    last_pressed_keysym = NoSymbol;

    for(int keycode = 0; keycode < 32 * 8 && last_pressed_keysym == NoSymbol; keycode++) {
        int bit = 1 << (keycode % 8);
        bool pressed = (current_keys[keycode / 8] & ~previous_keys[keycode / 8]) & bit;
        char text[4];
        KeySym key = pressed ? lookup_keysym(x_display, window, keycode, 0, text, sizeof(text), nullptr) : NoSymbol;
        bool bindable = std::find(std::begin(kUnbindableKeys), std::end(kUnbindableKeys), key) == std::end(kUnbindableKeys);

        if(bindable) {
            last_pressed_keysym = key;
        }
    }

    Window root;
    Window child;
    int root_x, root_y, window_x, window_y;
    unsigned int mask = 0;
#ifdef __APPLE__
    native::pointer(window_x, window_y, mask);
#else
    XQueryPointer(x_display, DefaultRootWindow(x_display), &root, &child, &root_x, &root_y, &window_x, &window_y, &mask);
#endif

    Module* gui_module = ModuleManager::instance().find("GUI");
    KeySym toggle_key = gui_module && gui_module->keybind != 0 ? static_cast<KeySym>(gui_module->keybind) : XK_Shift_R;
    Setting* allow_input = gui_module ? gui_module->setting("Allow Input") : nullptr;
    bool raw_input = allow_input && allow_input->bool_val;
    bool game_has_mouse = (!gui.is_visible() || raw_input) && game_focused;
    mouse_left_held = (mask & Button1Mask) && game_has_mouse;
    mouse_right_held = (mask & Button3Mask) && game_has_mouse;
    bool want_rshift = toggle_key == XK_Shift_R && game_focused;

    if(!want_rshift || jni_initialized) {
        grab(XK_Shift_R, rshift_grabbed, want_rshift);
    }

    bool can_toggle = game_focused && !gui.is_binding();
    bool was_open = gui.is_visible();
    bool toggle_pressed = can_toggle && key_just_pressed(toggle_key);
    bool toggle_released = gui_module && gui_module->hold_bind ? !key_down(toggle_key) : toggle_pressed;

    if(toggle_pressed && !was_open) {
        gui.set_visible(true);
        closing_phase = false;
    }

    if(can_toggle && was_open && (toggle_released || key_just_pressed(XK_Escape))) {
        gui.set_visible(false);
        closing_phase = true;
    }

    if(raw_input && gui.is_visible() != was_open) {
        leak_guard_frames = screen_was_open ? 0 : 20;
    }

    JNIEnv* env = game.env();
    jobject open_screen = game.is_ready() && game_focused && !gui.is_visible() ? game.current_screen(env) : nullptr;
    bool in_game = game_focused && !gui.is_visible() && !open_screen;
    jni_util::drop(env, {open_screen});

    for(auto& [profile, key] : config.profile_binds()) {
        bool pressed = key != 0 && static_cast<KeySym>(key) != toggle_key && key_just_pressed(static_cast<KeySym>(key));

        if(in_game && pressed) {
            config.load(profile);
        }
    }

    for(Module& module : ModuleManager::instance().all()) {
        KeySym key = static_cast<KeySym>(module.keybind);
        bool profile_bind = !config.profile_for_bind(module.keybind).empty();

        if(module.keybind == 0 || key == toggle_key || profile_bind) {
            continue;
        }

        if(module.hold_bind) {
            module.enabled = in_game && key_down(key);
            continue;
        }

        if(in_game && key_just_pressed(key)) {
            module.enabled = !module.enabled;
        }
    }

    ModuleManager::instance().update(env, in_game);

    if(!jni_initialized && env && game.is_ready() && game.screen_fid && game.player_fid && McNames::instance().movement_input_field) {
        init_jni(env);
    }

    bool gui_visible = gui.is_visible();
    bool ready = screen_ready && env;
    bool foreign_screen = ready && screen_state(env) == ScreenState::Foreign;
    bool leaked = foreign_screen && leak_guard_frames > 0;
    leak_guard_frames = ready && leak_guard_frames > 0 ? leak_guard_frames - 1 : leak_guard_frames;
    screen_was_open = ready ? foreign_screen && !leaked : screen_was_open;

    if(leaked) {
        set_screen(env, nullptr);
        leak_guard_frames = 0;
    }

    bool holding = (gui_visible || closing_phase) && !raw_input && env;

    if(holding && screen_ready && screen_state(env) != ScreenState::Ours) {
        jobject screen = game.current_screen(env);
        if(previous_screen) {
            env->DeleteGlobalRef(previous_screen);
        }
        previous_screen = screen ? env->NewGlobalRef(screen) : nullptr;
        jni_util::drop(env, {screen});
        set_screen(env, dummy_screen);
        set_in_game_focus(env, false);
    }

    for(const char* description : kMovementKeys) {
        jobject movement_key = holding ? keybind(description) : nullptr;

        if(movement_key && keybind_pressed_fid) {
            env->SetBooleanField(movement_key, keybind_pressed_fid, JNI_FALSE);
        }
    }

    jobject player = holding ? game.local_player(env) : nullptr;
    jobject movement = player && movement_input_fid ? env->GetObjectField(player, movement_input_fid) : nullptr;
    zero_float(env, player, living_forward_fid);
    zero_float(env, player, living_strafe_fid);
    zero_float(env, movement, input_forward_fid);
    zero_float(env, movement, input_strafe_fid);
    jni_util::drop(env, {movement, player});

    if(holding) {
        jni_util::clear(env);
        set_mouse_grabbed(env, false);
        drain_lwjgl_queue(env, "org/lwjgl/input/Keyboard");
    }

    bool passthrough_frame = gui_visible && raw_input && env;

    if(passthrough_frame && screen_ready && screen_state(env) == ScreenState::Ours) {
        env->SetObjectField(game.minecraft(), game.screen_fid, nullptr);
    }

    if(passthrough_frame && screen_ready) {
        set_in_game_focus(env, true);
        jni_util::clear(env);
    }

    if(passthrough_frame) {
        set_mouse_grabbed(env, false);
    }

    close_frames = closing_phase ? close_frames + 1 : 0;
    bool close_done = closing_phase && (raw_input || !key_down(toggle_key) || close_frames > 20);
    bool release_keys = close_done && !raw_input && ready;
    bool refocus = close_done && env && (raw_input || screen_ready) && game.minecraft();

    if(release_keys && unpress_all) {
        env->CallStaticVoidMethod(keybind_class, unpress_all);
        jni_util::clear(env);
    }

    if(release_keys && set_key_state) {
        env->CallStaticVoidMethod(keybind_class, set_key_state, 54, JNI_FALSE);
        env->CallStaticVoidMethod(keybind_class, set_key_state, 42, JNI_FALSE);
        jni_util::clear(env);
    }

    if(refocus) {
        drain_lwjgl_events(env);
        set_in_game_focus(env, false);
        set_screen(env, previous_screen);
        if(previous_screen) {
            env->DeleteGlobalRef(previous_screen);
        }
        previous_screen = nullptr;
    }

    if(refocus && !out_of_world(env)) {
        set_in_game_focus(env, true);
        set_mouse_grabbed(env, true);
        jni_util::clear(env);
    }

    if(refocus) {
        drain_lwjgl_events(env);
    }

    closing_phase = closing_phase && !close_done;
    grab(XK_Escape, esc_grabbed, (gui_visible || closing_phase) && game_focused);

    ImGuiIO& io = ImGui::GetIO();
    bool feed_mouse = gui_visible && game_focused;
    int mouse_x = 0;
    int mouse_y = 0;
    int child_x = 0;
    int child_y = 0;
    Window next_root;
    Window next_child;
    unsigned int next_mask;
#ifdef __APPLE__
    if(feed_mouse) {
        native::pointer(mouse_x, mouse_y, mask);
    }
#else
    child = None;

    if(feed_mouse) {
        XQueryPointer(
            x_display, window ? window : DefaultRootWindow(x_display), &root, &child, &root_x, &root_y, &mouse_x, &mouse_y, &mask);
    }

    while(child != None && XQueryPointer(x_display, child, &next_root, &next_child, &root_x, &root_y, &child_x, &child_y, &next_mask)) {
        mouse_x = child_x;
        mouse_y = child_y;
        child = next_child;
    }

#endif
    const unsigned int button_masks[3] = {Button1Mask, Button3Mask, Button2Mask};
    const bool held[3] = {mouse_left_held, mouse_right_held, false};

    for(int i = 0; i < 3; i++) {
        io.MouseDown[i] = feed_mouse && (mask & button_masks[i]) != 0;
        previous_raw_down[i] = raw_down[i];
        raw_down[i] = feed_mouse ? io.MouseDown[i] : held[i];
    }

#ifdef __APPLE__
    float scroll = native::scroll();
#else
    float scroll = 0.0f;
#endif
#ifndef __APPLE__
    XEvent scroll_event;

    while(feed_mouse && XCheckIfEvent(x_display, &scroll_event, is_scroll_event, nullptr)) {
        scroll += scroll_event.xbutton.button == 4 ? 1.0f : -1.0f;
    }

#endif
    const GlfwApi& glfw_functions = glfw();
    void* glfw_window =
        feed_mouse && glfw_functions.set_scroll_callback && glfw_functions.current_context ? glfw_functions.current_context() : nullptr;
    bool glfw_usable = glfw_window && !(glfw_functions.should_close && glfw_functions.should_close(glfw_window));

    if(!glfw_usable) {
        restore_scroll();
    }

    ScrollCallback previous_callback = glfw_usable ? glfw_functions.set_scroll_callback(glfw_window, on_glfw_scroll) : nullptr;
    original_scroll_callback = previous_callback && previous_callback != on_glfw_scroll ? previous_callback : original_scroll_callback;
    scroll_window = glfw_usable ? glfw_window : scroll_window;

    scroll_mutex.lock();
    float glfw_scroll = feed_mouse ? static_cast<float>(std::exchange(pending_scroll, 0.0)) : 0.0f;
    scroll_mutex.unlock();

    scroll = std::fabs(glfw_scroll) >= 0.01f ? glfw_scroll : scroll;
    jint wheel =
        feed_mouse && std::fabs(scroll) < 0.01f && env && mouse_class && get_dwheel ? env->CallStaticIntMethod(mouse_class, get_dwheel) : 0;
    wheel = env && jni_util::clear(env) ? 0 : wheel;

    if(wheel != 0) {
        scroll = wheel > 0 ? 1.0f : -1.0f;
    }

    if(feed_mouse && std::fabs(scroll) >= 0.01f) {
        io.AddMouseWheelEvent(0.0f, scroll);
    }

    io.MousePos = feed_mouse ? ImVec2(static_cast<float>(mouse_x), static_cast<float>(mouse_y)) : ImVec2(-1.0f, -1.0f);

    if(feed_mouse) {
        io.MouseWheel = scroll;
    }

    if(!gui_visible || gui.is_binding()) {
        return;
    }

    bool shift_held = key_down(XK_Shift_L) || key_down(XK_Shift_R);
    bool ctrl_held = key_down(XK_Control_L) || key_down(XK_Control_R);
    io.AddKeyEvent(ImGuiMod_Shift, shift_held);
    io.AddKeyEvent(ImGuiMod_Ctrl, ctrl_held);

    for(int keycode = 0; keycode < 32 * 8; keycode++) {
        int bit = 1 << (keycode % 8);
        bool changed = (current_keys[keycode / 8] ^ previous_keys[keycode / 8]) & bit;
        bool pressed = (current_keys[keycode / 8] & bit) != 0;
        char text[8] = {};
        int length = 0;

        if(!changed) {
            continue;
        }

        KeySym key = lookup_keysym(x_display, window, keycode, shift_held ? ShiftMask : 0, text, sizeof(text) - 1, &length);
        auto named_key = kImguiKeys.find(key);
        ImGuiKey imgui_key = named_key == kImguiKeys.end() ? ImGuiKey_None : named_key->second;
        imgui_key = key >= XK_a && key <= XK_z ? static_cast<ImGuiKey>(ImGuiKey_A + (key - XK_a)) : imgui_key;
        imgui_key = key >= XK_A && key <= XK_Z ? static_cast<ImGuiKey>(ImGuiKey_A + (key - XK_A)) : imgui_key;

        if(imgui_key != ImGuiKey_None) {
            io.AddKeyEvent(imgui_key, pressed);
        }

        if(pressed && length > 0 && !ctrl_held && text[0] >= 32) {
            io.AddInputCharacter(static_cast<unsigned char>(text[0]));
        }
    }
}

void Input::init_jni(JNIEnv* env) {
    Game& game = Game::instance();
    McNames& names = McNames::instance();
    jni_initialized = true;
    grab(XK_Shift_R, rshift_grabbed, true);

    jclass mouse = names.find_class(env, "org/lwjgl/input/Mouse");
    mouse_class = mouse ? static_cast<jclass>(env->NewGlobalRef(mouse)) : nullptr;
    set_grabbed = mouse ? env->GetStaticMethodID(mouse_class, "setGrabbed", "(Z)V") : nullptr;
    get_dwheel = mouse ? env->GetStaticMethodID(mouse_class, "getDWheel", "()I") : nullptr;
    is_grabbed = mouse ? env->GetStaticMethodID(mouse_class, "isGrabbed", "()Z") : nullptr;
    is_button_down = mouse ? env->GetStaticMethodID(mouse_class, "isButtonDown", "(I)Z") : nullptr;
    jni_util::clear(env);

    jclass keyboard = names.find_class(env, "org/lwjgl/input/Keyboard");
    keyboard_class = keyboard ? static_cast<jclass>(env->NewGlobalRef(keyboard)) : nullptr;
    is_key_down = keyboard ? env->GetStaticMethodID(keyboard_class, "isKeyDown", "(I)Z") : nullptr;
    jni_util::clear(env);

    jclass minecraft_class = names.find_class(env, names.minecraft_class);
    jclass living = names.find_class(env, names.living_class);
    jclass player = names.find_class(env, names.player_class);
    jclass movement = names.find_class(env, names.movement_input_class);
    jclass keybind = names.find_class(env, names.keybind_class);
    living_forward_fid = jni_util::field_id(env, living, names.living_forward_field, "F");
    living_strafe_fid = jni_util::field_id(env, living, names.living_strafe_field, "F");
    movement_input_fid = jni_util::field_id(env, player, names.movement_input_field, names.movement_input_sig);
    input_forward_fid = jni_util::field_id(env, movement, names.input_forward_field, "F");
    input_strafe_fid = jni_util::field_id(env, movement, names.input_strafe_field, "F");
    keybind_pressed_fid = jni_util::field_id(env, keybind, names.keybind_pressed_field, "Z");
    keybind_code_fid = jni_util::field_id(env, keybind, names.keybind_code_field, "I");
    keybind_press_time_fid = jni_util::field_id(env, keybind, names.keybind_press_time_field, "I");
    in_game_focus_fid = jni_util::field_id(env, minecraft_class, names.in_game_focus_field, "Z");
    display_screen = jni_util::method_id(env, minecraft_class, names.display_screen_name, names.display_screen_sig);
    keybind_class = keybind ? static_cast<jclass>(env->NewGlobalRef(keybind)) : nullptr;
    unpress_all = keybind && names.unpress_all_name ? env->GetStaticMethodID(keybind, names.unpress_all_name, "()V") : nullptr;
    unpress_all = jni_util::clear(env) ? nullptr : unpress_all;
    set_key_state = keybind && names.set_key_state_name ? env->GetStaticMethodID(keybind, names.set_key_state_name, "(IZ)V") : nullptr;
    set_key_state = jni_util::clear(env) ? nullptr : set_key_state;
    on_tick = keybind && names.on_tick_name ? env->GetStaticMethodID(keybind, names.on_tick_name, "(I)V") : nullptr;
    on_tick = jni_util::clear(env) ? nullptr : on_tick;

    jfieldID description_fid = jni_util::field_id(env, keybind, names.keybind_description_field, "Ljava/lang/String;");
    jfieldID settings_fid = jni_util::field_id(env, minecraft_class, names.settings_field, names.settings_sig);
    jobject settings = settings_fid && description_fid ? env->GetObjectField(game.minecraft(), settings_fid) : nullptr;
    jclass settings_class = !jni_util::clear(env) && settings ? env->GetObjectClass(settings) : nullptr;
    std::vector<jni_util::FieldInfo> settings_fields =
        settings_class ? jni_util::fields_of(jni_util::jvmti(env), settings_class) : std::vector<jni_util::FieldInfo>();
    std::string keybind_sig = names.keybind_class ? std::string("L") + names.keybind_class + ";" : "";

    for(const jni_util::FieldInfo& field : settings_fields) {
        jobject bind = field.sig == keybind_sig ? env->GetObjectField(settings, field.id) : nullptr;
        jstring text = !jni_util::clear(env) && bind ? static_cast<jstring>(env->GetObjectField(bind, description_fid)) : nullptr;
        const char* chars = !jni_util::clear(env) && text ? env->GetStringUTFChars(text, nullptr) : nullptr;
        std::string description = chars ? chars : "";

        if(chars) {
            env->ReleaseStringUTFChars(text, chars);
        }

        if(!description.empty() && !keybinds.count(description)) {
            keybinds[description] = env->NewGlobalRef(bind);
        }

        jni_util::drop(env, {text, bind});
    }

    jni_util::drop(env, {settings_class, settings, keybind, movement, player, living, keyboard, mouse});

    jclass parent =
        names.screen_class && names.draw_screen_name && names.pause_game_name ? names.find_class(env, names.screen_class) : nullptr;
    jclass class_class = env->FindClass("java/lang/Class");
    jmethodID get_loader = parent ? jni_util::method_id(env, class_class, "getClassLoader", "()Ljava/lang/ClassLoader;") : nullptr;
    jobject loader = get_loader ? env->CallObjectMethod(parent, get_loader) : nullptr;
    loader = jni_util::clear(env) ? nullptr : loader;
    jclass loader_class = loader ? env->GetObjectClass(loader) : nullptr;
    jmethodID load_class = jni_util::method_id(env, loader_class, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
    jstring screen_name = env->NewStringUTF(kScreenClassName);
    jclass screen_class = load_class ? static_cast<jclass>(env->CallObjectMethod(loader, load_class, screen_name)) : nullptr;
    screen_class = jni_util::clear(env) ? nullptr : screen_class;
    jni_util::drop(env, {screen_name, loader_class, class_class});

    if(!loader) {
        wraith_log << "[Wraith] Screen names missing, skipping screen setup" << std::endl;
        jni_util::drop(env, {parent, minecraft_class});

        return;
    }

    std::string screen = names.screen_class;
    ClassWriter writer;
    uint16_t this_class = writer.class_ref(kScreenClassName);
    uint16_t super_class = writer.class_ref(screen);
    uint16_t super_ctor = writer.method_ref(super_class, "<init>", "()V");
    writer.add_method("<init>", "()V", 1, 1, {0x2A, 0xB7, static_cast<uint8_t>(super_ctor >> 8), static_cast<uint8_t>(super_ctor), 0xB1});
    writer.add_method(names.pause_game_name, "()Z", 1, 1, {0x03, 0xAC});

    const char* empty_names[] = {
        names.draw_screen_name, names.key_typed_name, names.handle_keyboard_name, names.handle_input_name, names.handle_mouse_name};
    const char* empty_sigs[] = {"(IIF)V", "(CI)V", "()V", "()V", "()V"};
    const uint16_t empty_locals[] = {4, 3, 1, 1, 1};

    for(size_t i = 0; i < std::size(empty_names) && !screen_class; i++) {
        if(empty_names[i]) {
            writer.add_method(empty_names[i], empty_sigs[i], 0, empty_locals[i], {0xB1});
        }
    }

    std::vector<uint8_t> bytes = screen_class ? std::vector<uint8_t>() : writer.finish(this_class, super_class);
    screen_class = screen_class ? screen_class
                                : env->DefineClass(kScreenClassName, loader, reinterpret_cast<const jbyte*>(bytes.data()),
                                      static_cast<jsize>(bytes.size()));

    if(env->ExceptionCheck() && debug) {
        env->ExceptionDescribe();
    }

    if(env->ExceptionCheck()) {
        env->ExceptionClear();
        screen_class = nullptr;
        wraith_log << "[Wraith] Failed to define WraithScreen" << std::endl;
    }

    jmethodID ctor = jni_util::method_id(env, screen_class, "<init>", "()V");
    jobject screen_object = ctor ? env->NewObject(screen_class, ctor) : nullptr;
    screen_object = jni_util::clear(env) ? nullptr : screen_object;
    jfieldID minecraft_fid = screen_object && names.screen_minecraft_field
                                 ? jni_util::field_id(env, parent, names.screen_minecraft_field, names.screen_minecraft_sig)
                                 : nullptr;

    if(minecraft_fid) {
        env->SetObjectField(screen_object, minecraft_fid, game.minecraft());
    }

    dummy_screen = screen_object ? env->NewGlobalRef(screen_object) : nullptr;
    screen_ready = dummy_screen != nullptr;
    jni_util::drop(env, {screen_object, screen_class, loader, parent, minecraft_class});

    wraith_log << "[Wraith] Screen control " << (screen_ready ? "ready" : "failed") << " (display=" << (display_screen ? "ok" : "null")
               << " movement=" << (movement_input_fid ? "ok" : "null") << ")" << std::endl;
}

void Input::reset() {
    JNIEnv* env = Game::instance().env();

    grab(XK_Shift_R, rshift_grabbed, false);
    grab(XK_Escape, esc_grabbed, false);

    if(env && screen_ready) {
        set_screen(env, previous_screen);
    }

    if(env && !out_of_world(env)) {
        set_mouse_grabbed(env, true);
    }

    restore_scroll();
    std::vector<jobject> globals;

    for(const auto& [description, binding] : keybinds) {
        globals.push_back(binding);
    }

    globals.push_back(dummy_screen);
    globals.push_back(previous_screen);
    globals.push_back(mouse_class);
    globals.push_back(keyboard_class);
    globals.push_back(keybind_class);

    for(jobject global : globals) {
        if(env && global) {
            env->DeleteGlobalRef(global);
        }
    }

    *this = Input();
}

jobject Input::keybind(const std::string& description) const {
    auto found = keybinds.find(description);

    return found == keybinds.end() ? nullptr : found->second;
}

void Input::click_keybind(JNIEnv* env, jobject binding) {
    int key_code = keybind_code_fid ? env->GetIntField(binding, keybind_code_fid) : 0;
    int press_time = keybind_press_time_fid ? env->GetIntField(binding, keybind_press_time_fid) : 0;
    bool ticked = on_tick && key_code != 0;

    if(ticked) {
        env->CallStaticVoidMethod(keybind_class, on_tick, key_code);
        jni_util::clear(env);
    }

    if(keybind_press_time_fid && (!ticked || press_time == 0)) {
        env->SetIntField(binding, keybind_press_time_fid, press_time + 1);
    }

    set_keybind_down(env, binding, true);
}

void Input::set_keybind_down(JNIEnv* env, jobject binding, bool down) {
    int key_code = keybind_code_fid ? env->GetIntField(binding, keybind_code_fid) : 0;

    if(set_key_state && key_code != 0) {
        env->CallStaticVoidMethod(keybind_class, set_key_state, key_code, down);
        jni_util::clear(env);

        return;
    }

    if(keybind_pressed_fid) {
        env->SetBooleanField(binding, keybind_pressed_fid, down);
    }
}

bool Input::keybind_held(JNIEnv* env, jobject binding) {
    int key_code = keybind_code_fid ? env->GetIntField(binding, keybind_code_fid) : 0;
    jboolean held = JNI_FALSE;

    if(key_code > 0 && is_key_down) {
        held = env->CallStaticBooleanMethod(keyboard_class, is_key_down, key_code);
    }

    if(key_code < 0 && is_button_down) {
        held = env->CallStaticBooleanMethod(mouse_class, is_button_down, key_code + 100);
    }

    return !jni_util::clear(env) && held;
}

bool Input::key_down(KeySym key) const {
    return check(current_keys, key);
}

bool Input::key_just_pressed(KeySym key) const {
    return check(current_keys, key) && !check(previous_keys, key);
}

bool Input::raw_mouse_clicked(int button) const {
    return raw_down[button] && !previous_raw_down[button];
}

bool Input::raw_mouse_down(int button) const {
    return raw_down[button];
}

void Input::set_game_focused(bool focused) {
    if(game_focused && !focused) {
        grab(XK_Shift_R, rshift_grabbed, false);
        grab(XK_Escape, esc_grabbed, false);
    }

    game_focused = focused;
}

bool Input::system_cursor_hidden(JNIEnv* env) {
    if(!env || !mouse_class || !is_grabbed) {
        return false;
    }

    jboolean grabbed = env->CallStaticBooleanMethod(mouse_class, is_grabbed);

    return !jni_util::clear(env) && grabbed == JNI_TRUE;
}

bool Input::check(const char* keymap, KeySym key) const {
    if(!display) {
        return false;
    }

#ifdef __APPLE__
    KeyCode code = native::keycode(key);
    if(code == 255) {
        return false;
    }
#else
    KeyCode code = XKeysymToKeycode(display, key);
#endif

    return (keymap[code / 8] & (1 << (code % 8))) != 0;
}

void Input::grab(KeySym key, bool& grabbed, bool wanted) {
#ifdef __APPLE__

    grabbed = wanted;
#else

    if(grabbed == wanted || !display) {
        return;
    }

    KeyCode code = XKeysymToKeycode(display, key);
    Window root = DefaultRootWindow(display);
    grab_failed = false;
    auto previous_handler = XSetErrorHandler(on_grab_error);

    for(unsigned int mask : kLockMasks) {
        if(wanted) {
            XGrabKey(display, code, mask, root, False, GrabModeAsync, GrabModeAsync);
        }

        if(!wanted) {
            XUngrabKey(display, code, mask, root);
        }
    }

    XSync(display, False);
    XSetErrorHandler(previous_handler);
    grabbed = wanted && !grab_failed;

    if(wanted && key == XK_Shift_R) {
        wraith_log << "[Wraith] R-Shift grab " << (grabbed ? "ok" : "failed (WM conflict)") << std::endl;
    }

#endif
}

Input::ScreenState Input::screen_state(JNIEnv* env) {
    jobject screen = Game::instance().current_screen(env);
    bool ours = screen && dummy_screen && env->IsSameObject(screen, dummy_screen);
    ScreenState state = ours ? ScreenState::Ours : ScreenState::Foreign;
    jni_util::drop(env, {screen});

    return screen ? state : ScreenState::Empty;
}

void Input::set_screen(JNIEnv* env, jobject screen) {
    Game& game = Game::instance();

    if(screen_ready && display_screen) {
        env->CallVoidMethod(game.minecraft(), display_screen, screen);
        jni_util::clear(env);

        return;
    }

    if(game.screen_fid) {
        env->SetObjectField(game.minecraft(), game.screen_fid, screen);
    }
}

bool Input::out_of_world(JNIEnv* env) {
    if(!Game::instance().player_fid) {
        return true;
    }

    jobject player = Game::instance().local_player(env);
    jni_util::drop(env, {player});

    return player == nullptr;
}

void Input::set_in_game_focus(JNIEnv* env, bool focused) {
    if(in_game_focus_fid) {
        env->SetBooleanField(Game::instance().minecraft(), in_game_focus_fid, focused ? JNI_TRUE : JNI_FALSE);
    }
}

void Input::set_mouse_grabbed(JNIEnv* env, bool grabbed) {
    jboolean wanted = grabbed ? JNI_TRUE : JNI_FALSE;
    bool already = mouse_class && is_grabbed && env->CallStaticBooleanMethod(mouse_class, is_grabbed) == wanted;
    jni_util::clear(env);

    if(mouse_class && set_grabbed && !already) {
        env->CallStaticVoidMethod(mouse_class, set_grabbed, wanted);
        jni_util::clear(env);
    }

    const GlfwApi& glfw_functions = glfw();
    void* glfw_window = glfw_functions.set_input_mode && glfw_functions.current_context ? glfw_functions.current_context() : nullptr;

    if(glfw_window) {
        glfw_functions.set_input_mode(glfw_window, kGlfwCursorMode, grabbed ? kGlfwCursorDisabled : kGlfwCursorNormal);
    }
}
}
