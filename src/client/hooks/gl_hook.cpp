#include "gl_hook.h"
#if !defined(__APPLE__) && !defined(_WIN32)
#include "focus.h"
#endif
#include "gl_util.h"
#include "hook.h"
#include "../core/log.h"
#include "../gui/gui.h"
#include "../input/input.h"
#include "../jni/chat.h"
#include "../jni/game.h"
#include "../jni/jni_util.h"

#include <cstdio>
#include <chrono>

#ifdef __APPLE__
#include <OpenGL/OpenGL.h>
#import <Cocoa/Cocoa.h>
#include <objc/runtime.h>
#elif defined(_WIN32)
#include <windows.h>
#else
#include <X11/Xlib.h>
#endif

#include <imgui.h>
#include <imgui_impl_opengl3.h>
#ifdef __APPLE__
#include <imgui_impl_opengl2.h>
#endif

extern "C" void wraith_reset();
extern "C" void wraith_rendered();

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

#ifdef __APPLE__
using SwapBuffers = void (*)(id, SEL);
class SwapHook {
    Method swap_method = nullptr;
    IMP original_method = nullptr;
    IMP hooked_method = nullptr;

public:
    bool install(void*, void* detour) {
        swap_method = class_getInstanceMethod([NSOpenGLContext class], @selector(flushBuffer));
        if(!swap_method) {
            return false;
        }
        hooked_method = reinterpret_cast<IMP>(detour);
        original_method = method_setImplementation(swap_method, hooked_method);
        return original_method != nullptr;
    }
    void remove() {
        if(swap_method && original_method && method_getImplementation(swap_method) == hooked_method) {
            method_setImplementation(swap_method, original_method);
        }
    }
    void* target() {
        return reinterpret_cast<void*>(original_method);
    }
    template<class T> T original() {
        return reinterpret_cast<T>(original_method);
    }
};
#elif defined(_WIN32)
using SwapBuffers = BOOL (WINAPI *)(HDC);
using SwapHook = InlineHook;
#else
using SwapBuffers = void (*)(Display*, GLXDrawable);
using SwapHook = InlineHook;
#endif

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

SwapHook swap_hook;
GlFunctions gl;
bool imgui_ready = false;
int gl_major = 0;
std::chrono::steady_clock::time_point last_frame = {};

template<typename T> void load(T& function, const char* name) {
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
    const char* version = gl.get_string ? reinterpret_cast<const char*>(gl.get_string(kVersionString)) : nullptr;
    if(version) {
        std::sscanf(version, "%d.%d", &major, &minor);
    } else if(gl.get_integer) {
        gl.get_integer(kMajorVersion, &major);
        gl.get_integer(kMinorVersion, &minor);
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
#ifdef __APPLE__
    const char* glsl_version = modern_glsl ? "#version 150" : "#version 120";
#else
    const char* glsl_version = modern_glsl ? "#version 150" : "#version 130";
#endif

    set_unpack(kDefaultUnpack);
#ifdef __APPLE__
    if(gl_major < 3) {
        ImGui_ImplOpenGL2_Init();
    } else {
        ImGui_ImplOpenGL3_Init(glsl_version);
    }
#else
    ImGui_ImplOpenGL3_Init(glsl_version);
#endif
    Gui::instance().apply_theme();
    imgui_ready = true;

    wraith_log << "[Wraith] GUI initialized, GL " << gl_major << "." << minor << " using " << glsl_version << std::endl;
}

void update_frame_timing() {
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = viewport_size();

    auto now = std::chrono::steady_clock::now();
    if(last_frame.time_since_epoch().count()) {
        float delta = std::chrono::duration<float>(now - last_frame).count();
        io.DeltaTime = delta > 0 && delta < 0.1f ? delta : 1.0f / 60.0f;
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

#ifdef __APPLE__
    if(gl_major < 3) {
        ImGui_ImplOpenGL2_NewFrame();
    } else {
        ImGui_ImplOpenGL3_NewFrame();
    }
#else
    ImGui_ImplOpenGL3_NewFrame();
#endif
    ImGui::NewFrame();
    Gui::instance().render();
    ImGui::Render();
#ifdef __APPLE__
    if(gl_major < 3) {
        ImGui_ImplOpenGL2_RenderDrawData(ImGui::GetDrawData());
    } else {
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    }
#else
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
#endif

    restore_gl_state(state);
}

#if !defined(__APPLE__) && !defined(_WIN32)
Window input_window(Display* display, GLXDrawable drawable) {
    Window focused = 0;
    int revert = 0;
    XGetInputFocus(display, &focused, &revert);

    if(focused && focused != PointerRoot) {
        return focused;
    }

    return static_cast<Window>(drawable);
}

#endif
void tick_game() {
    Game& game = Game::instance();

    if(game.try_init() && chat::has_pending()) {
        chat::flush(game.env());
    }
}

void shutdown() {
    swap_hook.remove();

    if(imgui_ready) {
#ifdef __APPLE__
        if(gl_major < 3) {
            ImGui_ImplOpenGL2_Shutdown();
        } else {
            ImGui_ImplOpenGL3_Shutdown();
        }
#else
        ImGui_ImplOpenGL3_Shutdown();
#endif
        ImGui::DestroyContext();
    }

    imgui_ready = false;
    last_frame = {};
    gl = {};

    Input::instance().reset();
#if defined(__APPLE__) || defined(_WIN32)
    native::remove_input();
#endif
#if !defined(__APPLE__) && !defined(_WIN32)
    focus::reset();
#endif
    Game::instance().release();
    jni_util::shutdown();
    Gui::instance().reset();
}

#if !defined(__APPLE__) && !defined(_WIN32)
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
#elif defined(_WIN32)
BOOL WINAPI hooked_swap_buffers(HDC dc) {
    auto original = swap_hook.original<SwapBuffers>();
    if(!wglGetCurrentContext()) return original(dc);
    if(!imgui_ready) init_imgui();
    if(Gui::instance().should_unload()) {
        auto target = reinterpret_cast<SwapBuffers>(swap_hook.target());
        shutdown();
        wraith_reset();
        return target(dc);
    }
    update_frame_timing();
    Input& input = Input::instance();
    input.set_game_focused(native::focused());
    input.update(reinterpret_cast<Display*>(1), 0);
    tick_game();
    render_imgui();
    wraith_rendered();
    return original(dc);
}
#else
void hooked_swap_buffers(id context, SEL selector) {
    auto original = swap_hook.original<SwapBuffers>();
    if([NSOpenGLContext currentContext] != context) {
        return original(context, selector);
    }
    if(!imgui_ready) {
        init_imgui();
    }
    if(Gui::instance().should_unload()) {
        shutdown();
        wraith_reset();
        return original(context, selector);
    }
    update_frame_timing();
    Input& input = Input::instance();
    input.set_game_focused(native::focused());
    input.update(reinterpret_cast<Display*>(1), 0);
    tick_game();
    render_imgui();
    wraith_rendered();
    return original(context, selector);
}
#endif
}

bool install() {
#ifdef __APPLE__
    void* target = gl_util::resolve("CGLFlushDrawable");
#elif defined(_WIN32)
    void* target = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"gdi32.dll"), "SwapBuffers"));
#else
    void* target = gl_util::resolve("glXSwapBuffers");
#endif

    if(!target) {
        wraith_log << "[Wraith] Buffer swap function not found" << std::endl;

        return false;
    }

    if(!swap_hook.install(target, reinterpret_cast<void*>(hooked_swap_buffers))) {
        wraith_log << "[Wraith] Failed to hook buffer swap" << std::endl;

        return false;
    }

#if defined(__APPLE__) || defined(_WIN32)
    native::install_input();
#endif
    wraith_log << "[Wraith] Buffer swap hooked at " << target << std::endl;

    return true;
}
}
