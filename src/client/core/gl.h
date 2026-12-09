#pragma once

#include <dlfcn.h>

namespace wraith {
#ifdef __APPLE__
inline const char* kGlLibrary = "/System/Library/Frameworks/OpenGL.framework/OpenGL";
#endif

#ifndef __APPLE__
inline const char* kGlLibrary = "libGL.so.1";
#endif

template<typename Fn> bool load_gl(const char* name, Fn& target) {
    static void* library = dlopen(kGlLibrary, RTLD_NOW | RTLD_NOLOAD);
    target = reinterpret_cast<Fn>(dlsym(library ? library : RTLD_DEFAULT, name));

    return target != nullptr;
}

template<typename Fn> bool load_gl(const char* name, const char* fallback, Fn& target) {
    return load_gl(name, target) || load_gl(fallback, target);
}
}
