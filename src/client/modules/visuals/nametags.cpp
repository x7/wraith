#include "../module.h"
#include "../../core/log.h"
#include "../../gui/gui.h"
#include "../../jni/class_patch.h"
#include "../../jni/game.h"
#include "../../jni/item_icons.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../../jni/world_render.h"
#include "../utility/anti_bot.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool);
void render(Module& module);

Module create() {
    Module module;
    module.name = "Nametags";
    module.category = "Visuals";
    module.description = "Renders custom styled nametags through walls";
    Setting scale = make_slider("Scale", 1.0f, 0.5f, 2.0f, 0.05f);
    scale.suffix = "x";
    module.settings.push_back(scale);
    module.settings.push_back(make_toggle("Mobs", true));
    module.settings.push_back(make_toggle("Animals", true));
    module.settings.push_back(make_toggle("Render Own Nametag", false));
    module.settings.push_back(make_toggle("Equipment", true));
    module.update = update;
    module.render = render;

    return module;
}

RegisterModule registration(create);

enum class State {
    Unknown,
    Ready,
    Unavailable
};

struct Equip {
    player::StackInfo info;
    int slot;
    item_icons::Icon icon;
};

struct Tag {
    std::string text;
    player::Kind kind;
    float hp = 0.0f;
    float max_hp = 0.0f;
    float dist = 0.0f;
    float x = 0.0f;
    float y = 0.0f;
    std::vector<Equip> equip;
};

struct Layout {
    float font;
    float numbers;
    float scale;
    ImVec2 min;
    ImVec2 max;
};

struct ItemLook {
    std::vector<int> ids;
    ImU32 color;
    const uint16_t* mask;
};

constexpr double kLabelLift = 0.5;
constexpr float kFadeStart = 40.0f;
constexpr float kFadeEnd = 60.0f;
constexpr int kEquipOrder[] = {0, 4, 3, 2, 1};
constexpr int kSlots = 5;
constexpr ImU32 kGood = IM_COL32(72, 235, 110, 255);
constexpr ImU32 kHurt = IM_COL32(255, 198, 38, 255);
constexpr ImU32 kLow = IM_COL32(250, 70, 70, 255);
constexpr ImU32 kCard = IM_COL32(10, 11, 16, 115);
constexpr ImU32 kEdge = IM_COL32(255, 255, 255, 20);
constexpr ImU32 kShadow = IM_COL32(0, 0, 0, 35);
const char* kHideSig = "(Ljava/lang/Object;)Z";
const char* kHeart[9] = {"..KK.KK..", ".KRRKRRK.", "KRPRRRRRK", "KRRRRRRRK", "KDRRRRRDK", ".KDRRRDK.", "..KDRDK..", "...KDK...", "....K...."};
const uint16_t kHelmet[10] = {0x0FC, 0x1FE, 0x1FE, 0x1FE, 0x1CE, 0x186, 0x186, 0x000, 0x000, 0x000};
const uint16_t kChestplate[10] = {0x186, 0x1FE, 0x1FE, 0x1FE, 0x0FC, 0x078, 0x078, 0x000, 0x000, 0x000};
const uint16_t kLeggings[10] = {0x1FE, 0x1FE, 0x1CE, 0x186, 0x186, 0x186, 0x186, 0x000, 0x000, 0x000};
const uint16_t kBoots[10] = {0x186, 0x186, 0x186, 0x1CE, 0x1CE, 0x000, 0x000, 0x000, 0x000, 0x000};
const uint16_t kSword[10] = {0x002, 0x006, 0x00C, 0x018, 0x030, 0x060, 0x0F0, 0x060, 0x080, 0x000};
const uint16_t kBow[10] = {0x038, 0x0C4, 0x104, 0x204, 0x104, 0x0C4, 0x038, 0x000, 0x000, 0x000};
const uint16_t kApple[10] = {0x020, 0x0F8, 0x1FC, 0x1FC, 0x0F8, 0x000, 0x000, 0x000, 0x000, 0x000};
const uint16_t kPearl[10] = {0x070, 0x0F8, 0x1FC, 0x1FC, 0x0F8, 0x070, 0x000, 0x000, 0x000, 0x000};
const uint16_t kBlock[10] = {0x1FE, 0x201, 0x2FD, 0x285, 0x285, 0x285, 0x2FD, 0x201, 0x1FE, 0x000};
const uint16_t kGeneric[10] = {0x0FC, 0x1FE, 0x1FE, 0x1FE, 0x1FE, 0x0FC, 0x000, 0x000, 0x000, 0x000};
const uint16_t* kArmorMasks[kSlots] = {nullptr, kBoots, kLeggings, kChestplate, kHelmet};

const ItemLook kShapes[] = {
    {{298, 302, 306, 310, 314}, 0, kHelmet},
    {{299, 303, 307, 311, 315}, 0, kChestplate},
    {{300, 304, 308, 312, 316}, 0, kLeggings},
    {{301, 305, 309, 313, 317}, 0, kBoots},
    {{267, 268, 272, 276, 283}, 0, kSword},
    {{261, 346}, 0, kBow},
    {{322}, 0, kApple},
    {{368}, 0, kPearl},
};

const ItemLook kColors[] = {
    {{276, 278, 279, 310, 311, 312, 313, 57}, IM_COL32(43, 222, 222, 255), nullptr},
    {{267, 256, 257, 258, 306, 307, 308, 309, 42}, IM_COL32(230, 235, 240, 255), nullptr},
    {{283, 284, 285, 286, 314, 315, 316, 317, 41, 322}, IM_COL32(255, 215, 0, 255), nullptr},
    {{302, 303, 304, 305}, IM_COL32(165, 175, 185, 255), nullptr},
    {{5, 17, 162, 54, 58, 85, 298, 299, 300, 301, 268, 269, 270, 271}, IM_COL32(185, 120, 65, 255), nullptr},
    {{2, 3, 12, 13}, IM_COL32(135, 95, 55, 255), nullptr},
    {{49}, IM_COL32(50, 35, 75, 255), nullptr},
    {{46}, IM_COL32(220, 50, 40, 255), nullptr},
    {{30, 35}, IM_COL32(225, 225, 230, 255), nullptr},
    {{272, 273, 274, 275, 1, 4, 98}, IM_COL32(150, 150, 155, 255), nullptr},
    {{261, 346}, IM_COL32(185, 135, 75, 255), nullptr},
    {{368}, IM_COL32(40, 140, 125, 255), nullptr},
    {{373}, IM_COL32(220, 60, 180, 255), nullptr},
};

State state = State::Unknown;
jvmtiEnv* patcher = nullptr;
jclass renderer = nullptr;
jclass helper = nullptr;
jmethodID display_mid = nullptr;
jmethodID text_mid = nullptr;
std::string helper_name;
std::string can_render;
std::string self_gate;
std::string living_check;
std::vector<Tag> tags;
bool fresh = false;
bool covered = false;
bool overlay_live = false;
bool active = false;
bool show_mobs = true;
bool show_animals = true;
bool show_self = false;
bool show_equipment = true;
float scale = 1.0f;

bool wanted(player::Kind kind) {
    return player::kind_wanted(kind, show_mobs, show_animals);
}

jboolean JNICALL native_hide(JNIEnv* env, jclass, jobject entity) {
    bool shown = active && wanted(player::kind_of(env, entity)) && !anti_bot::is_bot(env, entity);

    return shown ? JNI_TRUE : JNI_FALSE;
}

bool invokes(const class_patch::Instruction& ins) {
    return ins.op >= 0xB6 && ins.op <= 0xB9;
}

size_t name_call(const std::vector<class_patch::Instruction>& code) {
    for(size_t i = 0; i + 1 < code.size(); i++) {
        bool component = invokes(code[i]) && code[i].desc.rfind("()L", 0) == 0;
        std::string type = component ? code[i].desc.substr(3, code[i].desc.size() - 4) : "";

        if(component && invokes(code[i + 1]) && code[i + 1].owner == type && code[i + 1].desc == "()Ljava/lang/String;") {
            return i;
        }
    }

    return code.size();
}

bool exact_check(const class_patch::Instruction& ins) {
    return invokes(ins) && ins.desc == living_check;
}

bool shows_names(const std::vector<class_patch::Instruction>& code) {
    return std::any_of(code.begin(), code.end(), exact_check) && name_call(code) < code.size();
}

bool bridges_living(const std::vector<class_patch::Instruction>& code) {
    return code.size() == 5 && code[0].op == 0x2A && code[2].op == 0xC0 && exact_check(code[3]) && code[4].op == 0xAC;
}

bool names_entity(const std::vector<class_patch::Instruction>& code) {
    return name_call(code) < code.size();
}

jmethodID method_in(JNIEnv* env, const std::string& owner, const std::string& name, const std::string& desc) {
    jclass cls = jni_util::load_class(env, renderer, owner);
    jmethodID id = cls ? jni_util::method_id(env, cls, name.c_str(), desc.c_str()) : nullptr;
    jni_util::drop(env, {cls});

    return id;
}

bool adopt_renderer(JNIEnv* env, jclass cls, const std::vector<class_patch::Instruction>& code) {
    renderer = static_cast<jclass>(env->NewGlobalRef(cls));
    env->DeleteLocalRef(cls);
    size_t at = name_call(code);
    display_mid = method_in(env, code[at].owner, code[at].name, code[at].desc);
    text_mid = method_in(env, code[at + 1].owner, code[at + 1].name, code[at + 1].desc);

    return display_mid && text_mid;
}

bool learn_renderer(JNIEnv* env, jobject self) {
    jclass cls = env->GetObjectClass(self);
    std::vector<std::string> chain = jni_util::class_chain(env, cls);
    env->DeleteLocalRef(cls);

    if(chain.size() < 2) {
        return false;
    }

    std::string living = chain[chain.size() - 2];
    std::string entity = chain.back();
    living_check = "(L" + living + ";)Z";
    class_patch::FoundMethod found = class_patch::find_loaded_method(env, patcher, "(L" + living + ";DDD)V", shows_names);

    if(found.cls) {
        can_render = std::find_if(found.code.begin(), found.code.end(), exact_check)->name;

        return adopt_renderer(env, found.cls, found.code);
    }

    class_patch::FoundMethod bridge = class_patch::find_loaded_method(env, patcher, "(L" + entity + ";)Z", bridges_living);

    if(!bridge.cls) {
        return false;
    }

    class_patch::FoundMethod base = class_patch::find_loaded_method(env, patcher, "(L" + entity + ";DDD)V", names_entity);
    can_render = bridge.code[3].name;
    jni_util::drop(env, {base.cls});

    jclass owner = jni_util::load_class(env, bridge.cls, bridge.code[3].owner);
    jni_util::drop(env, {bridge.cls});

    if(!owner || base.code.empty()) {
        jni_util::drop(env, {owner});
        return false;
    }

    return adopt_renderer(env, owner, base.code);
}

std::string gate_after(const std::vector<class_patch::Instruction>& code) {
    for(size_t idx = 0; idx + 4 < code.size(); idx++) {
        bool ored = exact_check(code[idx]) && code[idx].name == can_render && code[idx + 1].op == 0x9A;

        if(ored && exact_check(code[idx + 4]) && code[idx + 4].name != can_render) {
            return code[idx + 4].name;
        }
    }

    return "";
}

std::string find_gate() {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, renderer)) {
        std::string name = method.mods & jni_util::kNoBody ? "" : gate_after(class_patch::live_code(patcher, renderer, method.id));

        if(!name.empty()) {
            return name;
        }
    }

    return "";
}

std::vector<unsigned char> prefix_hide(const unsigned char* data, size_t length, const std::string& name) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, name, living_check, info);

    if(!code_pos) {
        return {};
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t hide_ref = pool.method_ref(pool.class_ref(helper_name), "hide", kHideSig);
    std::vector<uint8_t> prefix = {
        0x2B,
        0xB8, static_cast<uint8_t>(hide_ref >> 8), static_cast<uint8_t>(hide_ref),
        0x99, 0x00, 0x05,
        0x03,
        0xAC,
    };

    return class_patch::insert_prefix(data, length, info, code_pos, pool, prefix, 1);
}

std::vector<unsigned char> patch_renderer(const unsigned char* data, size_t length) {
    std::vector<unsigned char> ret = prefix_hide(data, length, can_render);

    if(ret.empty() || self_gate.empty()) {
        return ret;
    }

    std::vector<unsigned char> gated = prefix_hide(ret.data(), ret.size(), self_gate);

    return gated.empty() ? ret : gated;
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(redefined && helper && env->IsSameObject(redefined, renderer)) {
        class_patch::hand_back(jvmti, patch_renderer(data, static_cast<size_t>(length)), new_length, new_data);
    }
}

bool setup(JNIEnv* env, jobject self) {
    patcher = class_patch::create(env, on_class_file);

    if(!patcher || !learn_renderer(env, self)) {
        wraith_log << "[Wraith] Nametags: name renderer not found" << std::endl;

        return false;
    }

    helper_name = jni_util::class_name(patcher, renderer) + "$Nametags";
    helper = class_patch::native_helper(env, renderer, helper_name, {
        {"hide", kHideSig, reinterpret_cast<void*>(native_hide)},
    });
    self_gate = find_gate();
    bool ok = helper && class_patch::retransform(env, patcher, renderer);
    wraith_log << "[Wraith] Nametags: patched " << helper_name << "." << can_render << " gate=" << self_gate << " ok=" << ok << std::endl;

    return ok;
}

bool ready(JNIEnv* env) {
    if(state != State::Unknown) {
        return state == State::Ready;
    }

    jobject self = Game::instance().local_player(env);

    if(!self) {
        return false;
    }

    state = setup(env, self) ? State::Ready : State::Unavailable;
    env->DeleteLocalRef(self);

    return state == State::Ready;
}

std::string display_name(JNIEnv* env, jobject entity) {
    jobject component = env->CallObjectMethod(entity, display_mid);
    jobject text = !jni_util::clear(env) && component ? env->CallObjectMethod(component, text_mid) : nullptr;
    std::string name = !jni_util::clear(env) ? jni_util::to_string(env, text) : "";
    jni_util::drop(env, {text, component});

    return name;
}

void read_equipment(JNIEnv* env, jobject entity, Tag& tag) {
    for(int slot : kEquipOrder) {
        jobject stack = player::equipment(env, entity, slot);
        Equip equip = {{}, slot};

        if(stack && player::stack_info(env, stack, equip.info) && equip.info.id > 0) {
            equip.icon = item_icons::for_stack(env, stack, equip.info);
            tag.equip.push_back(equip);
        }

        jni_util::drop(env, {stack});
    }
}

bool place_tag(JNIEnv* env, jobject entity, const world_render::View& view, Tag& tag) {
    double min[3];
    double max[3];

    if(!world_render::shown_bounds(env, entity, view.partial, min, max)) {
        return false;
    }

    double top[3] = {(min[0] + max[0]) * 0.5, max[1] + kLabelLift, (min[2] + max[2]) * 0.5};
    double dx = top[0] - view.cam[0];
    double dy = min[1] - view.cam[1];
    double dz = top[2] - view.cam[2];
    tag.dist = static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz));

    return tag.dist < kFadeEnd && world_render::project(top, tag.x, tag.y);
}

void add_tag(JNIEnv* env, jobject entity, const world_render::View& view) {
    Tag tag;
    tag.kind = player::kind_of(env, entity);

    if(!wanted(tag.kind) || anti_bot::is_bot(env, entity) || !place_tag(env, entity, view, tag)) {
        return;
    }

    tag.text = display_name(env, entity);
    player::health(env, entity, tag.hp, tag.max_hp);

    if(show_equipment) {
        read_equipment(env, entity, tag);
    }

    tags.push_back(tag);
}

void collect(JNIEnv* env, const world_render::View& view) {
    if(!active || !view.through) {
        return;
    }

    tags.clear();
    item_icons::refresh(env);
    jobject self = Game::instance().local_player(env);
    jobject world = self ? player::world(env) : nullptr;
    jobjectArray all = world ? player::entities(env, world) : nullptr;
    jsize count = all ? env->GetArrayLength(all) : 0;
    bool own = show_self && player::view_mode(env) > 0;

    for(jsize i = 0; i < count; i++) {
        jobject entity = env->GetObjectArrayElement(all, i);

        if(entity && (own || !env->IsSameObject(entity, self))) {
            add_tag(env, entity, view);
        }

        jni_util::drop(env, {entity});
    }

    jni_util::drop(env, {all, world, self});
    fresh = true;
}

ImU32 tier(float value, float high, float mid, const ImU32 (&colors)[3]) {
    if(value > high) {
        return colors[0];
    }

    return value >= mid ? colors[1] : colors[2];
}

ImU32 name_color(player::Kind kind) {
    if(kind == player::Kind::Mob) {
        return IM_COL32(252, 130, 130, 255);
    }

    return kind == player::Kind::Animal ? IM_COL32(150, 240, 175, 255) : IM_COL32(255, 255, 255, 255);
}

const ItemLook* look_up(const ItemLook* list, size_t count, int id) {
    for(size_t i = 0; i < count; i++) {
        if(std::find(list[i].ids.begin(), list[i].ids.end(), id) != list[i].ids.end()) {
            return &list[i];
        }
    }

    return nullptr;
}

const uint16_t* item_mask(int id, int slot) {
    const ItemLook* shape = look_up(kShapes, std::size(kShapes), id);

    if(slot > 0) {
        return kArmorMasks[slot];
    }

    if(shape) {
        return shape->mask;
    }

    return id > 0 && id < 256 ? kBlock : kGeneric;
}

ImU32 item_color(int id) {
    const ItemLook* look = look_up(kColors, std::size(kColors), id);

    if(look) {
        return look->color;
    }

    return id > 0 && id < 256 ? IM_COL32(140, 140, 145, 255) : IM_COL32(200, 200, 205, 255);
}

ImU32 heart_color(char pixel) {
    switch(pixel) {
    case 'K':
        return IM_COL32(0, 0, 0, 255);
    case 'P':
        return IM_COL32(255, 200, 200, 255);
    case 'D':
        return IM_COL32(187, 19, 19, 255);
    default:
        return IM_COL32(255, 19, 19, 255);
    }
}

void draw_heart(ImDrawList* draw_list, ImVec2 pos, float size, float fade) {
    float px = size / 9.0f;

    for(int idx = 0; idx < 81; idx++) {
        char pixel = kHeart[idx / 9][idx % 9];

        if(pixel == '.') {
            continue;
        }

        ImVec2 a(std::floor(pos.x + (idx % 9) * px + 0.5f), std::floor(pos.y + (idx / 9) * px + 0.5f));
        ImVec2 b(std::floor(pos.x + (idx % 9 + 1) * px + 0.5f), std::floor(pos.y + (idx / 9 + 1) * px + 0.5f));
        draw_list->AddRectFilled(a, b, with_alpha(heart_color(pixel), fade));
    }
}

void draw_mask(ImDrawList* draw_list, const uint16_t* mask, ImVec2 pos, float size, ImU32 color) {
    float step = size / 10.0f;

    for(int idx = 0; idx < 100; idx++) {
        int row = idx / 10;
        int col = idx % 10;

        if(!((mask[row] >> (9 - col)) & 1)) {
            continue;
        }

        ImVec2 a(std::floor(pos.x + col * step + 0.5f), std::floor(pos.y + row * step + 0.5f));
        ImVec2 b(std::floor(pos.x + (col + 1) * step + 0.5f), std::floor(pos.y + (row + 1) * step + 0.5f));
        draw_list->AddRectFilled(a, b, color);
    }
}

void draw_item(ImDrawList* draw_list, const Equip& equip, ImVec2 pos, float size, float fade) {
    if(equip.icon.valid) {
        item_icons::draw(draw_list, equip.icon, pos, size, fade);

        return;
    }

    const uint16_t* mask = item_mask(equip.info.id, equip.slot);
    draw_mask(draw_list, mask, ImVec2(pos.x + 1.0f, pos.y + 1.0f), size, with_alpha(IM_COL32(0, 0, 0, 140), fade));
    draw_mask(draw_list, mask, pos, size, with_alpha(item_color(equip.info.id), fade));
}

void draw_panel(ImDrawList* draw_list, ImVec2 min, ImVec2 max, float rounding, float fade) {
    draw_list->AddRectFilled(ImVec2(min.x, min.y + 1.0f), ImVec2(max.x, max.y + 1.5f), with_alpha(kShadow, fade), rounding);
    draw_list->AddRectFilled(min, max, with_alpha(kCard, fade), rounding);
    draw_list->AddRect(min, max, with_alpha(kEdge, fade), rounding, 0, 1.0f);
}

void draw_durability(ImDrawList* draw_list, const player::StackInfo& info, ImVec2 slot_min, float slot, float sprite, float bar_y, float fade) {
    float pct = std::clamp(1.0f - static_cast<float>(info.damage) / info.max_damage, 0.0f, 1.0f);
    float margin = (slot - sprite) * 0.5f;
    float track = slot - margin * 2.0f;
    float bar_h = std::max(1.5f, slot * 0.08f);
    float x = slot_min.x + margin;
    ImU32 colors[3] = {kGood, kHurt, kLow};
    draw_list->AddRectFilled(ImVec2(x, bar_y), ImVec2(x + track, bar_y + bar_h), with_alpha(IM_COL32(0, 0, 0, 180), fade), bar_h * 0.5f);
    draw_list->AddRectFilled(ImVec2(x, bar_y), ImVec2(x + std::clamp(track * pct, 1.0f, track), bar_y + bar_h), with_alpha(tier(pct, 0.6f, 0.3f, colors), fade), bar_h * 0.5f);
}

void draw_count(ImDrawList* draw_list, ImFont* font, int count, ImVec2 slot_max, const Layout& layout, float fade) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%d", count);
    float size = std::max(8.0f, layout.font * 0.65f);
    ImVec2 dim = font->CalcTextSizeA(size, FLT_MAX, 0.0f, buf);
    ImVec2 pos(slot_max.x - dim.x - 2.0f * layout.scale, slot_max.y - dim.y - 1.5f * layout.scale);
    draw_list->AddText(font, size, ImVec2(pos.x + 1.0f, pos.y + 1.0f), with_alpha(IM_COL32(0, 0, 0, 200), fade), buf);
    draw_list->AddText(font, size, pos, with_alpha(IM_COL32(255, 255, 255, 255), fade), buf);
}

void draw_slot(ImDrawList* draw_list, ImFont* font, const Equip& equip, ImVec2 min, float size, const Layout& layout, float fade) {
    ImVec2 max(min.x + size, min.y + size);
    bool worn = equip.info.max_damage > 0;
    float sprite = std::floor(size * 0.72f);
    float sx = std::floor(min.x + (size - sprite) * 0.5f);
    float sy = std::floor(worn ? min.y + (size - sprite) * 0.28f : min.y + (size - sprite) * 0.5f);
    draw_panel(draw_list, min, max, std::max(1.5f, size * 0.18f), fade);
    draw_item(draw_list, equip, ImVec2(sx, sy), sprite, fade);

    if(worn) {
        draw_durability(draw_list, equip.info, min, size, sprite, std::floor(sy + sprite + std::max(1.0f, size * 0.05f)), fade);
    }

    if(equip.info.count > 1) {
        draw_count(draw_list, font, equip.info.count, max, layout, fade);
    }
}

void draw_equipment(ImDrawList* draw_list, ImFont* font, const Tag& tag, const Layout& layout, float fade) {
    float size = (layout.max.y - layout.min.y) * 1.08f;
    float gap = std::max(1.5f, 3.0f * layout.scale);
    float width = tag.equip.size() * size + (tag.equip.size() - 1) * gap;
    float x = std::floor(tag.x * ImGui::GetIO().DisplaySize.x - width * 0.5f + 0.5f);
    float y = std::floor(layout.min.y - size - std::max(2.5f, 3.5f * layout.scale) + 0.5f);

    for(size_t i = 0; i < tag.equip.size(); i++) {
        draw_slot(draw_list, font, tag.equip[i], ImVec2(std::floor(x + i * (size + gap) + 0.5f), y), size, layout, fade);
    }
}

void draw_tag(ImDrawList* draw_list, ImFont* font, const Tag& tag, float focal) {
    float fade = tag.dist > kFadeStart ? std::clamp(1.0f - (tag.dist - kFadeStart) / (kFadeEnd - kFadeStart), 0.0f, 1.0f) : 1.0f;
    float size = std::clamp(0.24f / std::max(tag.dist, 1.0f) * focal * scale * 0.88f, 9.5f * scale, 36.0f * scale);
    Layout layout = {size, size * 0.86f, size / font->FontSize, {}, {}};
    ImU32 hp_colors[3] = {kGood, kHurt, kLow};
    char hp_buf[16];
    char dist_buf[16];
    std::snprintf(hp_buf, sizeof(hp_buf), "%d", static_cast<int>(std::round(tag.hp)));
    std::snprintf(dist_buf, sizeof(dist_buf), "%dm", static_cast<int>(std::round(tag.dist)));
    std::vector<Span> spans = parse_spans(tag.text, name_color(tag.kind));
    float hp_w = font->CalcTextSizeA(layout.numbers, FLT_MAX, 0.0f, hp_buf).x;
    float dist_w = font->CalcTextSizeA(layout.numbers, FLT_MAX, 0.0f, dist_buf).x;
    float heart = std::max(7.5f, std::round(size * 0.6f));
    float pad_x = std::max(6.0f, std::round(7.5f * layout.scale));
    float pad_y = std::max(3.0f, std::round(4.0f * layout.scale));
    float heart_gap = std::max(2.5f, std::round(3.5f * layout.scale));
    float gap = std::max(3.5f, std::round(4.5f * layout.scale));
    float box_w = hp_w + heart_gap + heart + gap + spans_width(font, size, spans) + gap + dist_w + pad_x * 2.0f;
    float box_h = 0.72f * size + pad_y * 2.0f;
    ImVec2 display = ImGui::GetIO().DisplaySize;
    layout.min = ImVec2(std::floor(tag.x * display.x - box_w * 0.5f + 0.5f), std::floor(tag.y * display.y - box_h * 0.5f + 0.5f));
    layout.max = ImVec2(layout.min.x + box_w, layout.min.y + box_h);
    draw_panel(draw_list, layout.min, layout.max, std::max(2.5f, std::round(box_h * 0.22f)), fade);

    float mid = std::floor(layout.min.y + box_h * 0.5f + 0.5f);
    float text_y = std::floor(mid - 0.52f * size - 0.5f);
    float num_y = std::floor(mid - 0.52f * layout.numbers - 0.5f);
    float x = layout.min.x + pad_x;
    float pct = tag.max_hp > 0.0f ? std::clamp(tag.hp / tag.max_hp, 0.0f, 1.0f) : 1.0f;
    draw_list->AddText(font, layout.numbers, ImVec2(x, num_y), with_alpha(tier(pct, 0.6f, 0.3f, hp_colors), fade), hp_buf);
    x += hp_w + heart_gap;
    draw_heart(draw_list, ImVec2(x, std::floor(mid - heart * 0.5f - 0.5f)), heart, fade);
    x += heart + gap;

    x = draw_spans(draw_list, font, size, ImVec2(x, text_y), spans, fade);
    draw_list->AddText(font, layout.numbers, ImVec2(x + gap, num_y), with_alpha(distance_color(tag.dist), fade), dist_buf);

    if(!tag.equip.empty()) {
        draw_equipment(draw_list, font, tag, layout, fade);
    }
}

void draw_tags(ImDrawList* draw_list) {
    ImFont* font = Gui::instance().title_font();
    bool show = active && fresh && font;
    fresh = false;

    if(!show) {
        return;
    }

    std::sort(tags.begin(), tags.end(), [](const Tag& a, const Tag& b) {
        return a.dist > b.dist;
    });

    float focal = ImGui::GetIO().DisplaySize.y * 0.5f / world_render::tan_half_fov();

    for(const Tag& tag : tags) {
        draw_tag(draw_list, font, tag, focal);
    }
}

void render(Module&) {
    if(overlay_live || covered) {
        return;
    }

    draw_tags(ImGui::GetBackgroundDrawList());
}

void update(JNIEnv* env, Module& module, bool) {
    active = module.enabled && world_render::ready(env, collect) && ready(env);
    overlay_live = active && world_render::overlay(env, draw_tags);
    scale = module.setting("Scale")->float_val;
    show_mobs = module.setting("Mobs")->bool_val;
    show_animals = module.setting("Animals")->bool_val;
    show_self = module.setting("Render Own Nametag")->bool_val;
    show_equipment = module.setting("Equipment")->bool_val;
    covered = world_render::hud_covered(env);
}
}
}
