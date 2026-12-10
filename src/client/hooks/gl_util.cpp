#include "gl_util.h"
#include "../jni/game.h"
#include "../jni/jni_util.h"

#include "../platform/dynamic.h"
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#ifdef _WIN32
#include <tlhelp32.h>
#endif
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace wraith::gl_util {
namespace {
using GlGetProcAddress = void* (*)(const unsigned char*);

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
#ifdef _WIN32
        {"opengl32.dll", "gdi32.dll"}, {"opengl", "glfw", "lwjgl"});
#elif defined(__APPLE__)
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

GlGetProcAddress proc_address() {
    static GlGetProcAddress get_proc = nullptr;

    if(!get_proc) {
        get_proc = reinterpret_cast<GlGetProcAddress>(find_symbol(
#ifdef _WIN32
            "wglGetProcAddress"
#else
            "glXGetProcAddressARB"
#endif
        ));
    }

    if(!get_proc) {
        get_proc = reinterpret_cast<GlGetProcAddress>(find_symbol("glXGetProcAddress"));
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

#ifdef _WIN32
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    MODULEENTRY32W entry{sizeof(entry)};
    if(snapshot != INVALID_HANDLE_VALUE) {
        for(BOOL ok = Module32FirstW(snapshot, &entry); ok; ok = Module32NextW(snapshot, &entry)) {
            if(contains_any(std::filesystem::path(entry.szExePath).string(), path_keywords)) handles.push_back(entry.hModule);
        }
        CloseHandle(snapshot);
    }
#elif defined(__APPLE__)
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
    GlGetProcAddress get_proc = proc_address();

    if(!function && get_proc) {
        function = get_proc(reinterpret_cast<const unsigned char*>(name));
    }

    if(reinterpret_cast<uintptr_t>(function) <= 3 || function == reinterpret_cast<void*>(-1)) function = nullptr;
    return function ? function : find_symbol(name);
}
}
