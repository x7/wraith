#include "../hooks/hook.h"
#include <MinHook.h>

namespace wraith {
InlineHook::~InlineHook() {
    remove();
}
bool InlineHook::install(void* target, void* detour) {
    if(installed) {
        return false;
    }
    MH_STATUS status = MH_Initialize();
    if(status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED) {
        return false;
    }
    if(MH_CreateHook(target, detour, &trampoline) != MH_OK) {
        return false;
    }
    if(MH_EnableHook(target) != MH_OK) {
        MH_RemoveHook(target);
        trampoline = nullptr;
        return false;
    }
    target_function = target;
    installed = true;
    return true;
}
void InlineHook::remove() {
    if(!installed) {
        return;
    }
    MH_DisableHook(target_function);
    MH_RemoveHook(target_function);
    target_function = nullptr;
    trampoline = nullptr;
    installed = false;
}
}
