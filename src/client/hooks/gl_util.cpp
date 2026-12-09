#include "gl_util.h"
#include "../jni/game.h"
#include "../jni/jni_util.h"

#include <dlfcn.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#include <fstream>
#include <string>
#include <vector>

namespace wraith::gl_util {
namespace {
using GetProcAddress = void* (*)(const unsigned char*);

void add_loaded(std::vector<void*>& handles, const std::string& path) {
    void* handle = dlopen(path.c_str(), RTLD_LAZY | RTLD_GLOBAL | RTLD_NOLOAD);

    if(handle) {
        handles.push_back(handle);
    }
}

bool contains_any(const std::string& line, std::initializer_list<const char*> keywords) {
    for(const char* keyword : keywords) {
        if(line.find(keyword) != std::string::npos) {
            return true;
        }
    }

    return false;
}

const std::vector<void*>& gl_libraries() {
    static std::vector<void*> handles = loaded_libraries(
#ifdef __APPLE__
        {"/System/Library/Frameworks/OpenGL.framework/OpenGL"}, {"OpenGL", "glfw", "lwjgl"});
#else
        {"libGL.so.1", "libGL.so", "libOpenGL.so.0", "libGLX.so.0", "libGLdispatch.so.0", "libGLX_nvidia.so.0", "libGLX_mesa.so.0"},
        {"libGL", "libglfw", "libEGL", "liblwjgl"});

#endif
    return handles;
}

void* find_symbol(const char* name) {
    void* symbol = dlsym(RTLD_DEFAULT, name);

    for(void* handle : gl_libraries()) {
        if(symbol) {
            break;
        }

        symbol = dlsym(handle, name);
    }

    return symbol;
}

GetProcAddress proc_address() {
    static GetProcAddress get_proc = nullptr;

    if(!get_proc) {
        get_proc = reinterpret_cast<GetProcAddress>(find_symbol("glXGetProcAddressARB"));
    }

    if(!get_proc) {
        get_proc = reinterpret_cast<GetProcAddress>(find_symbol("glXGetProcAddress"));
    }

    return get_proc;
}

void* from_lwjgl3(const char* name) {
    JNIEnv* env = Game::instance().env();
    jclass gl = env ? env->FindClass("org/lwjgl/opengl/GL") : nullptr;

    if(!env || jni_util::clear(env) || !gl) {
        return nullptr;
    }

    jmethodID get_capabilities = env->GetStaticMethodID(gl, "getCapabilities", "()Lorg/lwjgl/opengl/GLCapabilities;");
    jobject capabilities = !jni_util::clear(env) && get_capabilities ? env->CallStaticObjectMethod(gl, get_capabilities) : nullptr;
    jclass capabilities_class = !jni_util::clear(env) && capabilities ? env->GetObjectClass(capabilities) : nullptr;
    jfieldID address_fid = capabilities_class ? env->GetFieldID(capabilities_class, name, "J") : nullptr;
    jlong address = !jni_util::clear(env) && address_fid ? env->GetLongField(capabilities, address_fid) : 0;

    jni_util::drop(env, {capabilities_class, capabilities, gl});

    return reinterpret_cast<void*>(address);
}
}

std::vector<void*> loaded_libraries(std::initializer_list<const char*> names, std::initializer_list<const char*> path_keywords) {
    std::vector<void*> handles;

    for(const char* name : names) {
        add_loaded(handles, name);
    }

#ifdef __APPLE__
    for(uint32_t i = 0; i < _dyld_image_count(); ++i) {
        const char* path = _dyld_get_image_name(i);
        if(path && contains_any(path, path_keywords)) {
            add_loaded(handles, path);
        }
    }
#else
    std::ifstream maps("/proc/self/maps");
    std::string line;

    while(std::getline(maps, line)) {
        size_t path_start = line.find('/');

        if(path_start != std::string::npos && contains_any(line, path_keywords)) {
            add_loaded(handles, line.substr(path_start));
        }
    }

#endif
    return handles;
}

void* resolve(const char* name) {
    void* function = from_lwjgl3(name);
    GetProcAddress get_proc = proc_address();

    if(!function && get_proc) {
        function = get_proc(reinterpret_cast<const unsigned char*>(name));
    }

    return function ? function : find_symbol(name);
}
}
