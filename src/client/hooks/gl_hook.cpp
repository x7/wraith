#include "gl_hook.h"
#include "focus.h"
#include "gl_util.h"
#include "hook.h"
#include "../core/log.h"
#include "../gui/gui.h"
#include "../input/input.h"
#include "../jni/chat.h"
#include "../jni/game.h"
#include "../jni/jni_util.h"

#include <cstdio>
#include <ctime>

#include <X11/Xlib.h>

#include <imgui.h>
#include <imgui_impl_opengl3.h>

extern "C" void wraith_reset();

namespace wraith::gl_hook {
namespace {
using GLenum = unsigned int;
using GLint = int;
using GLboolean = unsigned char;
using GLXDrawable = unsigned long;

constexpr GLenum kViewport = 0x0BA2;
constexpr GLenum kDepthTest = 0x0B71;
constexpr GLenum kBlend = 0x0BE2;
constexpr GLenum kCullFace = 0x0B44;
constexpr GLenum kScissorTest = 0x0C11;
constexpr GLenum kDepthWriteMask = 0x0B72;
constexpr GLenum kMatrixMode = 0x0BA0;
constexpr GLenum kModelView = 0x1700;
constexpr GLenum kMajorVersion = 0x821B;
constexpr GLenum kMinorVersion = 0x821C;
constexpr GLenum kVersionString = 0x1F02;
constexpr GLenum kUnpackParams[] = {0x0CF2, 0x0CF3, 0x0CF4, 0x0CF5};
constexpr GLint kDefaultUnpack[] = {0, 0, 0, 4};
constexpr GLenum kSavedCaps[] = {kDepthTest, kBlend, kCullFace, kScissorTest};

using SwapBuffers = void (*)(Display*, GLXDrawable);

struct GlFunctions {
    void (*get_integer)(GLenum, GLint*) = nullptr;
    void (*get_boolean)(GLenum, GLboolean*) = nullptr;
    void (*viewport)(GLint, GLint, GLint, GLint) = nullptr;
    void (*enable)(GLenum) = nullptr;
    void (*disable)(GLenum) = nullptr;
    GLboolean (*is_enabled)(GLenum) = nullptr;
    void (*depth_mask)(GLboolean) = nullptr;
    void (*matrix_mode)(GLenum) = nullptr;
    void (*pixel_store)(GLenum, GLint) = nullptr;
    const unsigned char* (*get_string)(GLenum) = nullptr;
};

struct SavedGlState {
    GLint viewport[4] = {};
    GLint matrix_mode = kModelView;
    GLboolean depth_mask = 1;
    GLboolean caps[4] = {};
    GLint unpack[4] = {0, 0, 0, 4};
};

InlineHook swap_hook;
GlFunctions gl;
bool imgui_ready = false;
int gl_major = 0;
timespec last_frame = {};

template <typename T>
void load(T& function, const char* name) {
    function = reinterpret_cast<T>(gl_util::resolve(name));
}

void load_gl_functions() {
    load(gl.get_integer, "glGetIntegerv");
    load(gl.get_boolean, "glGetBooleanv");
    load(gl.viewport, "glViewport");
    load(gl.enable, "glEnable");
    load(gl.disable, "glDisable");
    load(gl.is_enabled, "glIsEnabled");
    load(gl.depth_mask, "glDepthMask");
    load(gl.matrix_mode, "glMatrixMode");
    load(gl.pixel_store, "glPixelStorei");
    load(gl.get_string, "glGetString");
}

void set_unpack(const GLint* values) {
    if(!gl.pixel_store) {
        return;
    }

    for(int i = 0; i < 4; i++) {
        gl.pixel_store(kUnpackParams[i], values[i]);
    }
}

ImVec2 viewport_size() {
    GLint viewport[4] = {};

    if(gl.get_integer) {
        gl.get_integer(kViewport, viewport);
    }

    return ImVec2(static_cast<float>(viewport[2]), static_cast<float>(viewport[3]));
}

void read_gl_version(int& major, int& minor) {
    if(gl.get_integer) {
        gl.get_integer(kMajorVersion, &major);
        gl.get_integer(kMinorVersion, &minor);
    }

    const char* version = major == 0 && gl.get_string ? reinterpret_cast<const char*>(gl.get_string(kVersionString)) : nullptr;

    if(version) {
        std::sscanf(version, "%d.%d", &major, &minor);
    }
}

void init_imgui() {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    load_gl_functions();

    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    io.DisplaySize = viewport_size();

    int minor = 0;
    read_gl_version(gl_major, minor);
    bool modern_glsl = gl_major > 3 || (gl_major == 3 && minor >= 2);
    const char* glsl_version = modern_glsl ? "#version 150" : "#version 130";

    set_unpack(kDefaultUnpack);
    ImGui_ImplOpenGL3_Init(glsl_version);
    Gui::instance().apply_theme();
    imgui_ready = true;

    wraith_log << "[Wraith] GUI initialized, GL " << gl_major << "." << minor << " using " << glsl_version << std::endl;
}

void update_frame_timing() {
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = viewport_size();

    timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);

    if(last_frame.tv_sec != 0) {
        float delta_time = static_cast<float>(now.tv_sec - last_frame.tv_sec) + static_cast<float>(now.tv_nsec - last_frame.tv_nsec) * 1e-9f;
        io.DeltaTime = delta_time > 0.0f && delta_time < 0.1f ? delta_time : 1.0f / 60.0f;
    }

    last_frame = now;
}

SavedGlState save_gl_state() {
    SavedGlState state;

    if(gl.get_integer) {
        gl.get_integer(kViewport, state.viewport);

        for(int i = 0; i < 4; i++) {
            gl.get_integer(kUnpackParams[i], &state.unpack[i]);
        }
    }

    if(gl.get_integer && gl_major < 3) {
        gl.get_integer(kMatrixMode, &state.matrix_mode);
    }

    if(gl.get_boolean) {
        gl.get_boolean(kDepthWriteMask, &state.depth_mask);
    }

    for(int i = 0; gl.is_enabled && i < 4; i++) {
        state.caps[i] = gl.is_enabled(kSavedCaps[i]);
    }

    set_unpack(kDefaultUnpack);

    return state;
}

void restore_gl_state(const SavedGlState& state) {
    if(gl.viewport) {
        gl.viewport(state.viewport[0], state.viewport[1], state.viewport[2], state.viewport[3]);
    }

    if(gl.matrix_mode && gl_major < 3 && state.matrix_mode != 0) {
        gl.matrix_mode(static_cast<GLenum>(state.matrix_mode));
    }

    if(gl.depth_mask) {
        gl.depth_mask(state.depth_mask);
    }

    for(int i = 0; gl.is_enabled && i < 4; i++) {
        auto toggle = state.caps[i] ? gl.enable : gl.disable;
        toggle(kSavedCaps[i]);
    }

    set_unpack(state.unpack);
}

void render_imgui() {
    SavedGlState state = save_gl_state();

    ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();
    Gui::instance().render();
    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

    restore_gl_state(state);
}

Window input_window(Display* display, GLXDrawable drawable) {
    Window focused = 0;
    int revert = 0;
    XGetInputFocus(display, &focused, &revert);

    if(focused && focused != PointerRoot) {
        return focused;
    }

    return static_cast<Window>(drawable);
}

void tick_game() {
    Game& game = Game::instance();

    if(game.try_init() && chat::has_pending()) {
        chat::flush(game.env());
    }
}

void shutdown() {
    swap_hook.remove();

    if(imgui_ready) {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui::DestroyContext();
    }

    imgui_ready = false;
    last_frame = {};
    gl = {};

    Input::instance().reset();
    focus::reset();
    Game::instance().release();
    jni_util::shutdown();
    Gui::instance().reset();
}

void unload(Display* display, GLXDrawable drawable) {
    auto original_swap = reinterpret_cast<SwapBuffers>(swap_hook.target());

    wraith_log << "[Wraith] Unloading..." << std::endl;
    shutdown();
    wraith_reset();
    wraith_log << "[Wraith] Unloaded" << std::endl;

    original_swap(display, drawable);
}

void hooked_swap_buffers(Display* display, GLXDrawable drawable) {
    if(!imgui_ready) {
        init_imgui();
    }

    if(Gui::instance().should_unload()) {
        unload(display, drawable);

        return;
    }

    update_frame_timing();
    Input& input = Input::instance();
    input.set_game_focused(focus::game_focused(display, static_cast<Window>(drawable)));
    input.update(display, input_window(display, drawable));
    tick_game();

    render_imgui();
    swap_hook.original<SwapBuffers>()(display, drawable);
}
}

bool install() {
    void* target = gl_util::resolve("glXSwapBuffers");

    if(!target) {
        wraith_log << "[Wraith] glXSwapBuffers not found" << std::endl;

        return false;
    }

    if(!swap_hook.install(target, reinterpret_cast<void*>(hooked_swap_buffers))) {
        wraith_log << "[Wraith] Failed to hook glXSwapBuffers" << std::endl;

        return false;
    }

    wraith_log << "[Wraith] glXSwapBuffers hooked at " << target << std::endl;

    return true;
}
}
