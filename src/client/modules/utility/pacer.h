#pragma once

#include "../module.h"

#include <algorithm>
#include <chrono>

namespace wraith {
class Pacer {
public:
    void schedule(const Setting& delay) {
        wait(static_cast<int>(random_between(delay.float_val, delay.high_val)));
    }

    void wait(int ms) {
        next = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    }

    void follow(float cps) {
        auto gap = std::chrono::milliseconds(static_cast<int>(1000.0f / std::max(cps, 1.0f)));
        next = std::max(next, std::chrono::steady_clock::now() - kTick) + gap;
    }

    bool due() const {
        return std::chrono::steady_clock::now() >= next;
    }

private:
    static constexpr std::chrono::milliseconds kTick{50};
    std::chrono::steady_clock::time_point next;
};
}
