#pragma once

#include "../platform/dynamic.h"
#ifdef _WIN32
#include "../hooks/gl_util.h"
#endif

namespace wraith {
#ifdef _WIN32
inline const char* kGlLibrary = "opengl32.dll";
#endif
#ifdef __APPLE__
inline const char* kGlLibrary = "/System/Library/Frameworks/OpenGL.framework/OpenGL";
#endif

#if !defined(__APPLE__) && !defined(_WIN32)
inline const char* kGlLibrary = "libGL.so.1";
#endif

template<typename Fn> bool load_gl(const char* name, Fn& target) {
#ifdef _WIN32
    target = reinterpret_cast<Fn>(gl_util::resolve(name));
#else
    static void* library = dlopen(kGlLibrary, RTLD_NOW | RTLD_NOLOAD);
    target = reinterpret_cast<Fn>(dlsym(library ? library : RTLD_DEFAULT, name));
#endif

    return target != nullptr;
}

template<typename Fn> bool load_gl(const char* name, const char* fallback, Fn& target) {
    return load_gl(name, target) || load_gl(fallback, target);
}
}
