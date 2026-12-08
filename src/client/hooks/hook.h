#pragma once

#include <cstddef>
#include <cstdint>

namespace wraith {
class InlineHook {
public:
    InlineHook() = default;
    ~InlineHook();

    bool install(void* target, void* detour);
    void remove();

    template <typename T>
    T original() const {
        return reinterpret_cast<T>(trampoline);
    }

    void* target() const {
        return target_function;
    }

private:
    void* target_function = nullptr;
    void* trampoline = nullptr;
    uint8_t saved_bytes[32] = {};
    size_t stolen_size = 0;
    bool installed = false;
};
}
