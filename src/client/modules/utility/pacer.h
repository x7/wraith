#pragma once

#include "../module.h"

#include <chrono>

namespace wraith {
class Pacer {
public:
    void schedule(const Setting& delay) {
        int wait = static_cast<int>(random_between(delay.float_val, delay.high_val));
        next = std::chrono::steady_clock::now() + std::chrono::milliseconds(wait);
    }

    bool due() const {
        return std::chrono::steady_clock::now() >= next;
    }

private:
    std::chrono::steady_clock::time_point next;
};
}
