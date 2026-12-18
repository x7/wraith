#include "../module.h"
#include "../../gui/gui.h"
#include "../../jni/chunks.h"
#include "../../jni/game.h"
#include "../../jni/item_icons.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../../jni/world_render.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool);

Module create() {
    Module module;
    module.name = "Bedplates";
    module.category = "Visuals";
    module.description = "Shows the blocks defending each bed";
    Setting range = make_slider("Range", 48.0f, 16.0f, 96.0f, 16.0f);
    range.suffix = "m";
    Setting scale = make_slider("Scale", 1.0f, 0.5f, 2.0f, 0.05f);
    scale.suffix = "x";
    module.settings.push_back(range);
    module.settings.push_back(scale);
    module.settings.push_back(make_toggle("Distance", true));
    module.settings.push_back(make_toggle("Transparent", false));
    module.update = update;

    return module;
}

RegisterModule registration(create);

struct BlockPos {
    int x;
    int y;
    int z;
};

struct Bed {
    BlockPos first;
    BlockPos second;
    std::vector<uint16_t> layers;
};

struct Plate {
    std::vector<item_icons::Icon> icons;
    float dist = 0.0f;
    float depth = 0.0f;
    float x = 0.0f;
    float y = 0.0f;
};

struct Look {
    int id;
    const char* texture;
    const char* const* variants;
    int variant_count;
    bool flat;
};

using ColumnCache = std::map<std::pair<int, int>, chunks::Column>;

constexpr int kBed = 26;
constexpr int kAir = 0;
constexpr int kChunksPerUpdate = 2;
constexpr int kMaxLayers = 48;
constexpr int kWorldHeight = chunks::kSections * 16;
constexpr double kPlateLift = 0.8;
constexpr float kFadeShare = 0.2f;
constexpr int kSides[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};

const char* const kColors[16] = {"white", "orange", "magenta", "light_blue", "yellow", "lime", "pink", "gray", "silver", "cyan", "purple",
    "blue", "brown", "green", "red", "black"};
const char* const kWoods[6] = {"oak", "spruce", "birch", "jungle", "acacia", "big_oak"};

const Look kLooks[] = {
    {35, "wool_colored_", kColors, 16, false},
    {159, "hardened_clay_stained_", kColors, 16, false},
    {95, "glass_", kColors, 16, false},
    {5, "planks_", kWoods, 6, false},
    {172, "hardened_clay", nullptr, 0, false},
    {20, "glass", nullptr, 0, false},
    {121, "end_stone", nullptr, 0, false},
    {49, "obsidian", nullptr, 0, false},
    {65, "ladder", nullptr, 0, true},
    {30, "web", nullptr, 0, true},
    {8, "water_still", nullptr, 0, false},
    {9, "water_still", nullptr, 0, false},
    {10, "lava_still", nullptr, 0, false},
    {11, "lava_still", nullptr, 0, false},
    {1, "stone", nullptr, 0, false},
    {3, "dirt", nullptr, 0, false},
    {4, "cobblestone", nullptr, 0, false},
    {7, "bedrock", nullptr, 0, false},
    {12, "sand", nullptr, 0, false},
    {19, "sponge", nullptr, 0, false},
    {24, "sandstone_normal", nullptr, 0, false},
    {41, "gold_block", nullptr, 0, false},
    {42, "iron_block", nullptr, 0, false},
    {45, "brick", nullptr, 0, false},
    {46, "tnt_side", nullptr, 0, false},
    {57, "diamond_block", nullptr, 0, false},
    {79, "ice", nullptr, 0, false},
    {80, "snow", nullptr, 0, false},
    {82, "clay", nullptr, 0, false},
    {87, "netherrack", nullptr, 0, false},
    {88, "soul_sand", nullptr, 0, false},
    {89, "glowstone", nullptr, 0, false},
    {98, "stonebrick", nullptr, 0, false},
    {133, "emerald_block", nullptr, 0, false},
    {155, "quartz_block_side", nullptr, 0, false},
    {165, "slime", nullptr, 0, false},
    {174, "ice_packed", nullptr, 0, false},
};

chunks::Sweep<Bed> sweep;
std::vector<Plate> plates;
bool active = false;
float range = 48.0f;
float scale = 1.0f;
bool show_distance = true;
bool transparent = false;

const Look* look_of(int id) {
    for(const Look& look : kLooks) {
        if(look.id == id) {
            return &look;
        }
    }

    return nullptr;
}

uint16_t look_key(uint16_t block) {
    const Look* look = look_of(chunks::block_id(block));

    if(look && look->variants) {
        return block;
    }

    return static_cast<uint16_t>(chunks::block_id(block) << 4);
}

uint16_t block_at(JNIEnv* env, jobject world, ColumnCache& cache, int x, int y, int z) {
    if(y < 0 || y >= kWorldHeight) {
        return 0;
    }

    std::pair<int, int> key = {x >> 4, z >> 4};
    auto it = cache.find(key);

    if(it == cache.end()) {
        it = cache.emplace(key, chunks::Column{}).first;
        chunks::read(env, world, key.first, key.second, it->second);
    }

    const chunks::Section& section = it->second[y >> 4];

    return section.empty() ? 0 : section[chunks::block_index(x, y, z)];
}

int flat_distance(BlockPos from, int x, int z) {
    return std::abs(x - from.x) + std::abs(z - from.z);
}

uint16_t most_common(const std::map<uint16_t, int>& counts) {
    auto best = std::max_element(counts.begin(), counts.end(), [](const auto& a, const auto& b) {
        return a.second < b.second;
    });

    return best->first;
}

void count_ring(JNIEnv* env, jobject world, ColumnCache& cache, const Bed& bed, int y, int radius, std::map<uint16_t, int>& counts, int& spots) {
    int ring = radius == 0 ? 1 : radius * 4;

    for(int idx = 0; idx < ring * 2; idx++) {
        BlockPos center = idx < ring ? bed.first : bed.second;
        BlockPos other = idx < ring ? bed.second : bed.first;
        int step = idx % ring;
        int side = radius == 0 ? 0 : step / radius;
        int along = radius == 0 ? 0 : step % radius;
        int sign_x = side == 0 || side == 3 ? 1 : -1;
        int sign_z = side < 2 ? 1 : -1;
        int x = center.x + sign_x * (side % 2 == 0 ? radius - along : along);
        int z = center.z + sign_z * (side % 2 == 0 ? along : radius - along);
        int to_other = flat_distance(other, x, z);

        if(to_other < radius || (to_other == radius && idx >= ring)) {
            continue;
        }

        uint16_t block = block_at(env, world, cache, x, y, z);
        int id = chunks::block_id(block);
        spots += id == kBed ? 0 : 1;

        if(id != kBed && id != kAir) {
            counts[look_key(block)]++;
        }
    }
}

std::vector<uint16_t> read_layers(JNIEnv* env, jobject world, ColumnCache& cache, const Bed& bed) {
    std::vector<uint16_t> layers;

    for(int layer = 1; layer <= kMaxLayers; layer++) {
        std::map<uint16_t, int> counts;
        int spots = 0;

        for(int height = 0; height <= layer; height++) {
            count_ring(env, world, cache, bed, bed.first.y + height, layer - height, counts, spots);
        }

        int filled = 0;

        for(const auto& entry : counts) {
            filled += entry.second;
        }

        if(filled * 2 < spots || counts.empty()) {
            break;
        }

        layers.push_back(most_common(counts));
    }

    return layers;
}

void add_bed(JNIEnv* env, jobject world, ColumnCache& cache, BlockPos pos, std::vector<Bed>& beds) {
    BlockPos partner = pos;

    for(const auto& side : kSides) {
        BlockPos next = {pos.x + side[0], pos.y, pos.z + side[1]};

        if(chunks::block_id(block_at(env, world, cache, next.x, next.y, next.z)) == kBed) {
            partner = next;
            break;
        }
    }

    if(partner.x < pos.x || partner.z < pos.z) {
        return;
    }

    Bed bed = {pos, partner, {}};
    bed.layers = read_layers(env, world, cache, bed);

    if(!bed.layers.empty()) {
        beds.push_back(bed);
    }
}

std::vector<Bed> find_beds(JNIEnv* env, jobject world, int chunk_x, int chunk_z) {
    static chunks::Column column;
    ColumnCache cache;
    std::vector<Bed> beds;
    chunks::read(env, world, chunk_x, chunk_z, column);

    for(int idx = 0; idx < chunks::kSectionSize * chunks::kSections; idx++) {
        const chunks::Section& section = column[idx / chunks::kSectionSize];
        int offset = idx % chunks::kSectionSize;

        if(section.empty() || chunks::block_id(section[offset]) != kBed) {
            continue;
        }

        BlockPos pos = {chunk_x * 16 + (offset & 15), idx / chunks::kSectionSize * 16 + (offset >> 8), chunk_z * 16 + ((offset >> 4) & 15)};
        add_bed(env, world, cache, pos, beds);
    }

    return beds;
}

item_icons::Icon icon_of(JNIEnv* env, uint16_t block) {
    const Look* look = look_of(chunks::block_id(block));

    if(!look) {
        return {};
    }

    std::string texture = look->texture;

    if(look->variants) {
        texture += look->variants[chunks::block_meta(block) % look->variant_count];
    }

    std::string modern = "minecraft:blocks/" + texture;
    const char* const names[2] = {modern.c_str(), texture.c_str()};
    item_icons::Icon icon = item_icons::named(env, names);
    icon.cube = !look->flat;

    return icon;
}

void add_plate(JNIEnv* env, const Bed& bed, const world_render::View& view) {
    double top[3] = {(bed.first.x + bed.second.x) * 0.5 + 0.5, bed.first.y + bed.layers.size() + kPlateLift, (bed.first.z + bed.second.z) * 0.5 + 0.5};
    double dx = top[0] - view.cam[0];
    double dy = top[1] - view.cam[1];
    double dz = top[2] - view.cam[2];
    Plate plate;
    plate.dist = static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz));

    if(plate.dist > range || !world_render::project(top, plate.x, plate.y, &plate.depth)) {
        return;
    }

    for(uint16_t block : bed.layers) {
        plate.icons.push_back(icon_of(env, block));
    }

    plates.push_back(plate);
}

void learn_icons(JNIEnv* env) {
    jobject self = Game::instance().local_player(env);

    for(int slot = 0; self && !item_icons::learned() && slot < player::kHotbarSize; slot++) {
        jobject stack = player::hotbar_stack(env, self, slot);
        item_icons::learn(env, stack);
        jni_util::drop(env, {stack});
    }

    jni_util::drop(env, {self});
    item_icons::refresh(env);
}

void draw_plate_of(ImDrawList* draw_list, ImFont* font, const Plate& plate, float focal) {
    float fade = std::clamp((range - plate.dist) / (range * kFadeShare), 0.0f, 1.0f);

    if(fade <= 0.0f) {
        return;
    }

    float size = std::max(11.0f, std::round(std::clamp(0.22f * focal / std::max(plate.dist, 1.0f), 14.0f, 36.0f) * scale));
    float icon = std::round(size * 1.12f);
    float gap = std::max(2.0f, std::round(size * 0.16f));
    float padding = std::max(6.0f, std::round(size * 0.32f));
    float height = icon + 2.0f * std::round(size * 0.27f);
    float number_size = std::max(13.0f, std::round(size * 0.82f));
    float blocks_width = plate.icons.size() * (icon + gap) - gap;
    float width = blocks_width + 2.0f * padding;
    std::string distance;

    if(show_distance) {
        distance = std::to_string(static_cast<int>(std::round(plate.dist))) + "m";
        width += 2.0f * padding + std::ceil(font->CalcTextSizeA(number_size, FLT_MAX, 0.0f, distance.c_str()).x);
    }

    ImVec2 display = ImGui::GetIO().DisplaySize;
    ImVec2 start(std::round(plate.x * display.x - width * 0.5f), std::round(plate.y * display.y - height));
    ImVec2 end(start.x + width, start.y + height);
    float middle = start.y + height * 0.5f;
    world_render::set_depth(draw_list, plate.depth);

    if(!transparent) {
        float rounding = std::round(height * 0.15f);
        draw_plate(draw_list, start, end, rounding, fade, theme::border_hi);
        draw_list->AddRectFilled(start, end, with_alpha(theme::soft, fade * 0.08f), rounding);
    }

    if(show_distance) {
        float divider = start.x + blocks_width + padding * 2.0f;

        if(!transparent) {
            float half_line = std::round(icon * 0.32f);
            draw_list->AddLine(ImVec2(divider, middle - half_line), ImVec2(divider, middle + half_line), with_alpha(theme::text, fade * 0.23f));
        }

        const ImFontGlyph* digit = font->FindGlyph('0');
        float digit_center = (digit->Y0 + digit->Y1) * 0.5f / font->FontSize;
        ImVec2 text_pos(divider + padding, std::round(middle - number_size * digit_center));

        if(transparent) {
            for(const auto& offset : kSides) {
                ImVec2 outline(text_pos.x + offset[0], text_pos.y + offset[1]);
                draw_list->AddText(font, number_size, outline, with_alpha(IM_COL32(0, 0, 0, 200), fade), distance.c_str());
            }
        }

        draw_list->AddText(font, number_size, text_pos, with_alpha(theme::text, fade), distance.c_str());
    }

    float block_left = start.x + padding;

    for(const auto& block : plate.icons) {
        float center_offset = block.cube ? 0.54f : 0.5f;
        ImVec2 pos(block_left, std::round(middle - icon * center_offset));
        block_left += icon + gap;

        if(block.valid) {
            item_icons::draw(draw_list, block, pos, icon, fade);
            continue;
        }

        ImVec2 inset(pos.x + gap, pos.y + gap);
        ImVec2 corner(pos.x + icon - gap, pos.y + icon - gap);
        draw_list->AddRect(inset, corner, with_alpha(theme::muted, fade), 2.0f);
    }
}

void draw_plates(ImDrawList* draw_list) {
    ImFont* font = Gui::instance().nametag_font();

    if(!font) {
        return;
    }

    std::sort(plates.begin(), plates.end(), [](const Plate& a, const Plate& b) {
        return a.dist > b.dist;
    });

    float focal = ImGui::GetIO().DisplaySize.y * 0.5f / world_render::tan_half_fov();

    for(const Plate& plate : plates) {
        draw_plate_of(draw_list, font, plate, focal);
    }
}

void collect(JNIEnv* env, const world_render::View& view) {
    if(!active || !view.through) {
        return;
    }

    plates.clear();
    learn_icons(env);
    sweep.each([&](const Bed& bed) {
        add_plate(env, bed, view);
    });
    world_render::draw_in_world(draw_plates);
}

void update(JNIEnv* env, Module& module, bool) {
    active = module.enabled && world_render::ready(env, collect) && chunks::ready(env);
    range = module.setting("Range")->float_val;
    scale = module.setting("Scale")->float_val;
    show_distance = module.setting("Distance")->bool_val;
    transparent = module.setting("Transparent")->bool_val;

    jobject world = active ? player::world(env) : nullptr;
    jobject self = world ? Game::instance().local_player(env) : nullptr;
    double pos[3];

    if(self && world_render::position(env, self, 1.0f, pos)) {
        sweep.step(env, world, pos, range, kChunksPerUpdate, [&](int chunk_x, int chunk_z) {
            return find_beds(env, world, chunk_x, chunk_z);
        });
    }

    jni_util::drop(env, {self, world});
}
}
}
