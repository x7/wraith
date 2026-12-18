#include "../module.h"
#include "../../core/log.h"
#include "../../jni/chunks.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../../jni/world_render.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool);
void build_kinds();

struct Kind {
    const char* name;
    bool on;
    std::vector<int> ids;
    float color[3];
};

const Kind kKinds[] = {
    {"Diamond", true, {56}, {0.36f, 0.93f, 0.96f}},
    {"Gold", true, {14}, {0.99f, 0.93f, 0.29f}},
    {"Iron", false, {15}, {0.85f, 0.69f, 0.58f}},
    {"Emerald", true, {129}, {0.09f, 0.87f, 0.38f}},
    {"Redstone", false, {73, 74}, {1.0f, 0.15f, 0.15f}},
    {"Lapis", false, {21}, {0.15f, 0.4f, 0.95f}},
    {"Coal", false, {16}, {0.35f, 0.35f, 0.35f}},
    {"Chests", true, {54, 130, 146}, {1.0f, 0.67f, 0.0f}},
    {"Spawners", true, {52}, {0.65f, 0.35f, 1.0f}},
};

constexpr size_t kKindCount = std::size(kKinds);

Module create() {
    Module module;
    module.name = "Block ESP";
    module.category = "Visuals";
    module.description = "Highlights ores, chests and spawners through walls";
    Setting range = make_slider("Range", 32.0f, 16.0f, 64.0f, 16.0f);
    range.suffix = "m";
    Setting thickness = make_slider("Thickness", 2.0f, 1.0f, 5.0f, 0.5f);
    thickness.suffix = "px";
    module.settings.push_back(range);
    module.settings.push_back(thickness);

    for(const Kind& kind : kKinds) {
        module.settings.push_back(make_toggle(kind.name, kind.on));
    }

    module.update = update;
    build_kinds();

    return module;
}

RegisterModule registration(create);

struct Found {
    int x;
    int y;
    int z;
    int kind;
};

constexpr double kGrow = 0.02;
constexpr float kAlpha = 0.9f;
constexpr int kChunksPerUpdate = 4;
constexpr int kMaxId = 4096;

std::array<int8_t, kMaxId> kind_of;
std::array<bool, kKindCount> shown = {};
chunks::Sweep<Found> sweep;
bool active = false;
float range = 32.0f;
float thickness = 2.0f;

void build_kinds() {
    kind_of.fill(-1);

    for(size_t k = 0; k < kKindCount; k++) {
        for(int id : kKinds[k].ids) {
            kind_of[id] = static_cast<int8_t>(k);
        }
    }
}

void draw_block(const Found& block, const double* cam) {
    double dx = block.x - cam[0];
    double dy = block.y - cam[1];
    double dz = block.z - cam[2];

    if(!shown[block.kind] || dx * dx + dy * dy + dz * dz > static_cast<double>(range) * range) {
        return;
    }

    double min[3] = {dx - kGrow, dy - kGrow, dz - kGrow};
    double max[3] = {dx + 1.0 + kGrow, dy + 1.0 + kGrow, dz + 1.0 + kGrow};
    world_render::color(kKinds[block.kind].color, kAlpha);
    world_render::box(min, max);
}

void draw(JNIEnv*, const world_render::View& view) {
    if(!active) {
        return;
    }

    world_render::begin_lines(view.through, thickness);
    sweep.each([&](const Found& block) {
        draw_block(block, view.cam);
    });
    world_render::end_lines();
}

void scan_section(const chunks::Section& blocks, int bx, int by, int bz, std::vector<Found>& found) {
    for(int idx = 0; idx < static_cast<int>(blocks.size()); idx++) {
        int kind = kind_of[chunks::block_id(blocks[idx])];

        if(kind >= 0) {
            found.push_back({bx + (idx & 15), by + (idx >> 8), bz + ((idx >> 4) & 15), kind});
        }
    }
}

std::vector<Found> scan_chunk(JNIEnv* env, jobject world, int cx, int cz) {
    static chunks::Column column;
    std::vector<Found> found;
    chunks::read(env, world, cx, cz, column);

    for(int i = 0; i < chunks::kSections; i++) {
        scan_section(column[i], cx * 16, i * 16, cz * 16, found);
    }

    return found;
}

void update(JNIEnv* env, Module& module, bool) {
    active = module.enabled && world_render::ready(env, draw) && chunks::ready(env);
    range = module.setting("Range")->float_val;
    thickness = module.setting("Thickness")->float_val;

    for(size_t k = 0; k < kKindCount; k++) {
        shown[k] = module.setting(kKinds[k].name)->bool_val;
    }

    jobject world = active ? player::world(env) : nullptr;
    jobject player = world ? Game::instance().local_player(env) : nullptr;

    double pos[3];

    if(player && world_render::position(env, player, 1.0f, pos)) {
        sweep.step(env, world, pos, range, kChunksPerUpdate, [&](int chunk_x, int chunk_z) {
            return scan_chunk(env, world, chunk_x, chunk_z);
        });
    }

    jni_util::drop(env, {player, world});
}
}
}
