#include "focus.h"
#include "../core/log.h"
#include "../jni/game.h"
#include "../jni/jni_util.h"
#include "../jni/mc_mappings.h"

namespace wraith::focus {
namespace {
constexpr jint kGlfwFocused = 0x00020001;

struct FocusSources {
    bool resolved = false;
    jclass display_class = nullptr;
    jmethodID is_active = nullptr;
    jclass glfw_class = nullptr;
    jmethodID current_context = nullptr;
    jmethodID window_attrib = nullptr;
};

FocusSources sources;
bool x_error = false;

int on_x_error(Display*, XErrorEvent*) {
    x_error = true;

    return 0;
}

jmethodID static_method(JNIEnv* env, jclass cls, const char* name, const char* sig) {
    jmethodID method = cls ? env->GetStaticMethodID(cls, name, sig) : nullptr;

    return jni_util::clear(env) ? nullptr : method;
}

jclass global_class(JNIEnv* env, jclass cls, bool keep) {
    jclass global = keep ? static_cast<jclass>(env->NewGlobalRef(cls)) : nullptr;
    jni_util::drop(env, {cls});

    return global;
}

void resolve_sources(JNIEnv* env) {
    McNames& names = McNames::instance();
    sources.resolved = true;

    jclass display = names.find_class(env, "org/lwjgl/opengl/Display");
    sources.is_active = static_method(env, display, "isActive", "()Z");
    sources.display_class = global_class(env, display, sources.is_active);

    jclass glfw = names.find_class(env, "org/lwjgl/glfw/GLFW");
    sources.current_context = static_method(env, glfw, "glfwGetCurrentContext", "()J");
    sources.window_attrib = static_method(env, glfw, "glfwGetWindowAttrib", "(JI)I");
    sources.glfw_class = global_class(env, glfw, sources.current_context && sources.window_attrib);
}

int glfw_focused(JNIEnv* env) {
    jlong window = env->CallStaticLongMethod(sources.glfw_class, sources.current_context);

    if(jni_util::clear(env) || window == 0) {
        return -1;
    }

    jint focused = env->CallStaticIntMethod(sources.glfw_class, sources.window_attrib, window, kGlfwFocused);

    if(jni_util::clear(env)) {
        return -1;
    }

    return focused ? 1 : 0;
}

int display_focused(JNIEnv* env) {
    jboolean active = env->CallStaticBooleanMethod(sources.display_class, sources.is_active);

    if(jni_util::clear(env)) {
        return -1;
    }

    return active ? 1 : 0;
}

int jni_focused() {
    Game& game = Game::instance();
    JNIEnv* env = game.is_ready() ? game.env() : nullptr;

    if(!env) {
        return -1;
    }

    if(!sources.resolved) {
        resolve_sources(env);
    }

    int focused = sources.glfw_class ? glfw_focused(env) : -1;

    if(focused < 0 && sources.display_class) {
        focused = display_focused(env);
    }

    return focused;
}

bool x11_focused(Display* display, Window game_window) {
    if(!display || !game_window) {
        return true;
    }

    Window focused = 0;
    int revert = 0;
    XGetInputFocus(display, &focused, &revert);

    if(!focused || focused == PointerRoot) {
        return false;
    }

    if(focused == game_window) {
        return true;
    }

    x_error = false;
    auto previous_handler = XSetErrorHandler(on_x_error);
    bool found = false;
    bool tree_ok = false;
    Window current = game_window;

    for(int depth = 0; current && depth < 16 && !found; depth++) {
        Window root = 0;
        Window parent = 0;
        Window* children = nullptr;
        unsigned int child_count = 0;
        bool queried = XQueryTree(display, current, &root, &parent, &children, &child_count);
        XSync(display, False);

        if(!queried || x_error) {
            break;
        }

        tree_ok = true;
        XFree(children);

        if(!parent || parent == root) {
            break;
        }

        current = parent;
        found = current == focused;
    }

    XSync(display, False);
    XSetErrorHandler(previous_handler);

    return found || !tree_ok;
}
}

bool game_focused(Display* display, Window game_window) {
    static bool cached = true;
    static int frame = 0;

    if(frame++ % 10 != 0) {
        return cached;
    }

    int jni_state = jni_focused();
    cached = jni_state >= 0 ? jni_state == 1 : x11_focused(display, game_window);

    return cached;
}

void reset() {
    JNIEnv* env = Game::instance().env();

    for(jclass cls : {sources.display_class, sources.glfw_class}) {
        if(env && cls) {
            env->DeleteGlobalRef(cls);
        }
    }

    sources = {};
}
}
