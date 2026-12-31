#pragma once

#include <jni.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <mutex>
#include <utility>
#include <vector>

namespace wraith::chunks {
constexpr int kSectionSize = 4096;
constexpr int kSections = 16;
constexpr int kWorldHeight = kSections * 16;

using Section = std::vector<uint16_t>;
using Column = std::array<Section, kSections>;
using ColumnCache = std::map<std::pair<int, int>, Column>;

bool ready(JNIEnv* env);
bool read(JNIEnv* env, jobject world, int chunk_x, int chunk_z, Column& column);
uint16_t block_at(JNIEnv* env, jobject world, ColumnCache& cache, int x, int y, int z);

inline int block_id(uint16_t block) {
    return block >> 4;
}

inline int block_meta(uint16_t block) {
    return block & 15;
}

inline int block_index(int x, int y, int z) {
    return ((y & 15) << 8) | ((z & 15) << 4) | (x & 15);
}

template<typename Found> class Sweep {
public:
    template<typename Scan> void step(JNIEnv* env, jobject world, const double pos[3], float range, int per_update, Scan scan) {
        track(env, world);
        int player_chunk_x = static_cast<int>(std::floor(pos[0] / 16.0));
        int player_chunk_z = static_cast<int>(std::floor(pos[2] / 16.0));
        int radius = static_cast<int>(std::ceil(range / 16.0f));
        int side = radius * 2 + 1;

        for(int n = 0; n < per_update; n++) {
            int idx = cursor++ % (side * side);
            int chunk_x = player_chunk_x - radius + idx % side;
            int chunk_z = player_chunk_z - radius + idx / side;
            std::vector<Found> found = scan(chunk_x, chunk_z);
            std::lock_guard<std::mutex> lock(mutex);
            results[{chunk_x, chunk_z}] = std::move(found);
        }

        prune(player_chunk_x, player_chunk_z, radius);
    }

    template<typename Visit> void each(Visit visit) {
        std::lock_guard<std::mutex> lock(mutex);

        for(const auto& entry : results) {
            for(const Found& found : entry.second) {
                visit(found);
            }
        }
    }

private:
    void track(JNIEnv* env, jobject world) {
        if(world_ref && env->IsSameObject(world_ref, world)) {
            return;
        }

        if(world_ref) {
            env->DeleteGlobalRef(world_ref);
        }

        world_ref = env->NewGlobalRef(world);
        std::lock_guard<std::mutex> lock(mutex);
        results.clear();
    }

    void prune(int player_chunk_x, int player_chunk_z, int radius) {
        std::lock_guard<std::mutex> lock(mutex);

        for(auto it = results.begin(); it != results.end();) {
            bool far = std::abs(it->first.first - player_chunk_x) > radius || std::abs(it->first.second - player_chunk_z) > radius;
            it = far ? results.erase(it) : std::next(it);
        }
    }

    jobject world_ref = nullptr;
    std::map<std::pair<int, int>, std::vector<Found>> results;
    std::mutex mutex;
    int cursor = 0;
};
}
