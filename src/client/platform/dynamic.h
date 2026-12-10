#pragma once
#ifndef _WIN32
#include <dlfcn.h>
#else
#include <windows.h>
#include <tlhelp32.h>
constexpr int RTLD_NOW = 0, RTLD_LAZY = 0, RTLD_GLOBAL = 0, RTLD_NOLOAD = 0;
inline void* const RTLD_DEFAULT = nullptr;
inline void* dlopen(const char* name, int) {
    return GetModuleHandleA(name);
}
inline int dlclose(void*) {
    return 0;
}
inline void* dlsym(void* module, const char* name) {
    if(module) {
        return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(module), name));
    }
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    if(snapshot == INVALID_HANDLE_VALUE) {
        return nullptr;
    }
    MODULEENTRY32W entry{sizeof(entry)};
    void* symbol = nullptr;
    for(BOOL ok = Module32FirstW(snapshot, &entry); ok && !symbol; ok = Module32NextW(snapshot, &entry)) {
        symbol = reinterpret_cast<void*>(GetProcAddress(entry.hModule, name));
    }
    CloseHandle(snapshot);
    return symbol;
}
#endif
