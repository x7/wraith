#include "../../gui/gui.h"
#include "../../config/config_manager.h"
#include "../../core/log.h"
#include "../../input/input.h"
#include "../../jni/chat.h"
#include "../../jni/game.h"

#include "../../gui/fonts/quicksand_font.h"
#include "../../gui/fonts/barlow_bold.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <imgui_internal.h>

namespace wraith {
namespace {
Module create() {
    Module module;
    module.name = "GUI";
    module.category = "Visuals";
    module.description = "ClickGUI for module settings";
    module.bind_only = true;
    Setting scale = make_slider("Scale", 100.0f, 75.0f, 150.0f, 5.0f);
    scale.suffix = "%";
    Setting dim = make_slider("Background Dim", 45.0f, 0.0f, 90.0f, 5.0f);
    dim.suffix = "%";
    module.settings.push_back(make_toggle("Allow Input", false));
    module.settings.push_back(scale);
    module.settings.push_back(dim);
    module.settings.push_back(make_toggle("Chat Messages", false));

    return module;
}

RegisterModule registration(create);
}

void chat::notify(const std::string& message) {
    Module* gui = ModuleManager::instance().find("GUI");

    if(gui && !gui->setting("Chat Messages")->bool_val) {
        return;
    }

    queue("§b[§dWraith§b] " + message);
}

float frame_time() {
    float delta_time = ImGui::GetIO().DeltaTime;

    return delta_time > 0.0f ? delta_time : 1.0f / 60.0f;
}

float animate(float current, float target, float speed) {
    float next = current + (target - current) * (1.0f - std::exp(-speed * frame_time()));

    return std::fabs(target - next) < 0.0005f ? target : next;
}

float ease_out(float progress) {
    progress = std::clamp(progress, 0.0f, 1.0f);

    return 1.0f - (1.0f - progress) * (1.0f - progress) * (1.0f - progress);
}

float smooth(float progress) {
    progress = std::clamp(progress, 0.0f, 1.0f);

    return progress * progress * (3.0f - 2.0f * progress);
}

ImVec2 text_size(ImFont* font, const char* text) {
    return font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, text);
}

std::string fit_text(ImFont* font, const std::string& text, float max_width) {
    if(text_size(font, text.c_str()).x <= max_width) {
        return text;
    }

    std::string shortened = text;

    while(shortened.size() > 3 && text_size(font, (shortened + "..").c_str()).x > max_width) {
        shortened.pop_back();
    }

    return shortened + "..";
}

ImU32 mix(ImU32 from, ImU32 to, float amount) {
    ImVec4 start = ImGui::ColorConvertU32ToFloat4(from);
    ImVec4 end = ImGui::ColorConvertU32ToFloat4(to);
    ImVec4 blended(start.x + (end.x - start.x) * amount, start.y + (end.y - start.y) * amount, start.z + (end.z - start.z) * amount, start.w + (end.w - start.w) * amount);

    return ImGui::ColorConvertFloat4ToU32(blended);
}

ImU32 with_alpha(ImU32 color, float alpha) {
    int faded = static_cast<int>(((color >> IM_COL32_A_SHIFT) & 0xFF) * alpha);

    return (color & ~IM_COL32_A_MASK) | (static_cast<ImU32>(faded) << IM_COL32_A_SHIFT);
}

ImU32 distance_color(float dist) {
    if(dist > 20.0f) {
        return IM_COL32(85, 230, 115, 255);
    }

    return dist >= 8.0f ? IM_COL32(255, 205, 55, 255) : IM_COL32(250, 75, 75, 255);
}

ImU32 health_color(float pct) {
    pct = std::clamp(pct, 0.0f, 1.0f);

    if(pct > 0.5f) {
        return mix(IM_COL32(255, 205, 55, 255), IM_COL32(85, 230, 115, 255), (pct - 0.5f) * 2.0f);
    }

    return mix(IM_COL32(250, 75, 75, 255), IM_COL32(255, 205, 55, 255), pct * 2.0f);
}

ImU32 mc_color(char code, ImU32 fallback) {
    static const uint8_t colors[16][3] = {
        {40, 40, 40}, {0, 0, 170}, {0, 170, 0}, {0, 170, 170}, {170, 0, 0}, {170, 0, 170}, {255, 170, 0}, {170, 170, 170},
        {85, 85, 85}, {85, 85, 255}, {85, 255, 85}, {85, 255, 255}, {255, 85, 85}, {255, 85, 255}, {255, 255, 85}, {255, 255, 255},
    };
    std::string hex = "0123456789abcdef";
    size_t idx = hex.find(static_cast<char>(std::tolower(static_cast<unsigned char>(code))));

    if(code == 'r' || code == 'R') {
        return fallback;
    }

    return idx == std::string::npos ? 0 : IM_COL32(colors[idx][0], colors[idx][1], colors[idx][2], 255);
}

namespace {
size_t code_at(const std::string& text, size_t pos) {
    bool utf = static_cast<uint8_t>(text[pos]) == 0xC2 && pos + 1 < text.size() && static_cast<uint8_t>(text[pos + 1]) == 0xA7;

    if(utf) {
        return 2;
    }

    return static_cast<uint8_t>(text[pos]) == 0xA7 ? 1 : 0;
}
}

std::vector<Span> parse_spans(const std::string& text, ImU32 fallback) {
    std::vector<Span> spans;
    Span cur = {"", fallback};

    for(size_t pos = 0; pos < text.size(); pos++) {
        size_t skip = code_at(text, pos);

        if(!skip) {
            cur.text.push_back(text[pos]);
            continue;
        }

        ImU32 next = pos + skip < text.size() ? mc_color(text[pos + skip], fallback) : 0;
        pos += skip;

        if(next && !cur.text.empty()) {
            spans.push_back(cur);
            cur.text.clear();
        }

        cur.color = next ? next : cur.color;
    }

    if(!cur.text.empty()) {
        spans.push_back(cur);
    }

    return spans;
}

float spans_width(ImFont* font, float size, const std::vector<Span>& spans) {
    float width = 0.0f;

    for(const Span& span : spans) {
        width += font->CalcTextSizeA(size, FLT_MAX, 0.0f, span.text.c_str()).x;
    }

    return width;
}

float draw_spans(ImDrawList* draw_list, ImFont* font, float size, ImVec2 pos, const std::vector<Span>& spans, float alpha) {
    for(const Span& span : spans) {
        draw_list->AddText(font, size, pos, with_alpha(span.color, alpha), span.text.c_str());
        pos.x += font->CalcTextSizeA(size, FLT_MAX, 0.0f, span.text.c_str()).x;
    }

    return pos.x;
}

ImU32 team_color(char code) {
    ImU32 color = code ? mc_color(code, 0) : 0;

    return color ? color : IM_COL32(255, 255, 255, 255);
}

namespace {
constexpr float kPointerRadians = 3.14159265f / 180.0f;
constexpr ImU32 kPointerOutline = IM_COL32(0, 0, 0, 160);
constexpr ImU32 kPointerShadow = IM_COL32(0, 0, 0, 200);
constexpr ImU32 kPointerLabel = IM_COL32(255, 255, 255, 255);
constexpr float kPointerNotch = 0.4f;
constexpr float kPointerLabelGap = 3.0f;
}

void draw_pointer(ImDrawList* draw_list, const PointerLook& look, float angle, ImU32 color, const char* label) {
    ImVec2 center(ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.5f);
    ImVec2 dir(std::sin(angle * kPointerRadians), -std::cos(angle * kPointerRadians));
    ImVec2 side(-dir.y * look.size * 0.6f, dir.x * look.size * 0.6f);
    ImVec2 base(center.x + dir.x * look.radius, center.y + dir.y * look.radius);
    ImVec2 tip(base.x + dir.x * look.size, base.y + dir.y * look.size);
    ImVec2 left(base.x + side.x, base.y + side.y);
    ImVec2 right(base.x - side.x, base.y - side.y);
    ImVec2 notch(base.x + dir.x * look.size * kPointerNotch, base.y + dir.y * look.size * kPointerNotch);

    if(look.arrow) {
        ImVec2 points[4] = {tip, left, notch, right};
        draw_list->AddTriangleFilled(tip, left, notch, color);
        draw_list->AddTriangleFilled(tip, notch, right, color);
        draw_list->AddPolyline(points, 4, kPointerOutline, ImDrawFlags_Closed, 1.0f);
    }

    if(!look.arrow) {
        draw_list->AddTriangleFilled(tip, left, right, color);
        draw_list->AddTriangle(tip, left, right, kPointerOutline, 1.0f);
    }

    ImFont* font = Gui::instance().title_font();

    if(!font || !label || !label[0]) {
        return;
    }

    float text_size = std::max(10.0f, look.size * 1.2f);
    ImVec2 dim = font->CalcTextSizeA(text_size, FLT_MAX, 0.0f, label);
    float reach = (std::fabs(dir.x) * dim.x + std::fabs(dir.y) * dim.y) * 0.5f + kPointerLabelGap;
    ImVec2 pos(tip.x + dir.x * reach - dim.x * 0.5f, tip.y + dir.y * reach - dim.y * 0.5f);
    draw_list->AddText(font, text_size, ImVec2(pos.x + 1.0f, pos.y + 1.0f), kPointerShadow, label);
    draw_list->AddText(font, text_size, pos, kPointerLabel, label);
}

void scale_vertices(ImDrawList* draw_list, int start, ImVec2 pivot, float scale) {
    for(int idx = start; idx < draw_list->VtxBuffer.Size; idx++) {
        ImVec2& pos = draw_list->VtxBuffer[idx].pos;
        pos = ImVec2(pivot.x + (pos.x - pivot.x) * scale, pivot.y + (pos.y - pivot.y) * scale);
    }
}

ImVec2 offset(ImVec2 center, float x, float y) {
    return ImVec2(center.x + x, center.y + y);
}

ImVec2 on_circle(ImVec2 center, float angle, float radius) {
    return offset(center, std::cos(angle) * radius, std::sin(angle) * radius);
}

void put_text(ImDrawList* draw_list, ImFont* font, ImVec2 pos, ImU32 color, const char* text) {
    draw_list->AddText(font, font->FontSize, ImVec2(std::round(pos.x), std::round(pos.y)), color, text);
}

void draw_shadow(ImDrawList* draw_list, ImVec2 min, ImVec2 max, float rounding, float shadow_size, float opacity) {
    const int passes = 14;

    for(int i = passes; i >= 1; i--) {
        float progress = static_cast<float>(i) / passes;
        float expand = progress * shadow_size;
        float drop = progress * 4.0f;
        float alpha = opacity * smooth(1.0f - progress) * 255.0f / passes * 3.0f;

        if(alpha >= 1.0f) {
            draw_list->AddRectFilled(ImVec2(min.x - expand, min.y - expand + drop), ImVec2(max.x + expand, max.y + expand + drop), IM_COL32(0, 0, 0, static_cast<int>(alpha)), rounding + expand);
        }
    }
}

void draw_plate(ImDrawList* draw_list, ImVec2 start, ImVec2 end, float rounding, float fade, ImU32 tint) {
    float drop = std::max(1.0f, std::round(rounding * 0.16f));
    ImVec2 shadow_start(start.x - 1.0f, start.y + drop);
    ImVec2 shadow_end(end.x + 1.0f, end.y + drop + 1.0f);
    draw_list->AddRectFilled(shadow_start, shadow_end, with_alpha(IM_COL32(0, 0, 0, 60), fade), rounding + 1.0f);
    int first_vertex = draw_list->VtxBuffer.Size;
    draw_list->AddRectFilled(start, end, with_alpha(theme::sidebar, fade * 0.94f), rounding);
    ImVec2 fade_end(std::min(end.x, start.x + (end.y - start.y) * 2.6f), end.y);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(draw_list, first_vertex, draw_list->VtxBuffer.Size, start, fade_end,
        mix(theme::panel, tint, 0.14f), theme::sidebar);
    draw_list->AddRect(start, end, with_alpha(theme::text, fade * 0.12f), rounding);
    draw_list->AddLine(ImVec2(start.x + rounding, start.y + 0.5f), ImVec2(end.x - rounding, start.y + 0.5f), with_alpha(theme::text, fade * 0.12f));
}

void draw_gear(ImDrawList* draw_list, ImVec2 center, ImU32 color) {
    const int teeth = 6;
    const float inner = 5.3f;
    const float outer = 7.6f;
    const float step = IM_PI * 2.0f / teeth;
    const float root = step * 0.26f;
    const float top = step * 0.17f;

    for(int i = 0; i < teeth; i++) {
        float angle = i * step;
        draw_list->PathLineTo(on_circle(center, angle - root, inner));
        draw_list->PathLineTo(on_circle(center, angle - top, outer));
        draw_list->PathLineTo(on_circle(center, angle + top, outer));
        draw_list->PathArcTo(center, inner, angle + root, angle + step - root, 5);
    }

    draw_list->PathStroke(color, ImDrawFlags_Closed, 1.5f);
    draw_list->AddCircle(center, 2.4f, color, 0, 1.5f);
}

void draw_category_icon(ImDrawList* draw_list, const std::string& name, ImVec2 center, ImU32 color) {
    if(name == "Combat") {
        draw_list->AddCircle(center, 5.0f, color, 0, 1.5f);
        draw_list->AddLine(offset(center, 0.0f, -8.0f), offset(center, 0.0f, -3.0f), color, 1.5f);
        draw_list->AddLine(offset(center, 0.0f, 3.0f), offset(center, 0.0f, 8.0f), color, 1.5f);
        draw_list->AddLine(offset(center, -8.0f, 0.0f), offset(center, -3.0f, 0.0f), color, 1.5f);
        draw_list->AddLine(offset(center, 3.0f, 0.0f), offset(center, 8.0f, 0.0f), color, 1.5f);

        return;
    }

    if(name == "Movement") {
        draw_list->AddLine(offset(center, -6.0f, -5.0f), offset(center, -1.0f, 0.0f), color, 1.6f);
        draw_list->AddLine(offset(center, -1.0f, 0.0f), offset(center, -6.0f, 5.0f), color, 1.6f);
        draw_list->AddLine(offset(center, 0.0f, -5.0f), offset(center, 5.0f, 0.0f), color, 1.6f);
        draw_list->AddLine(offset(center, 5.0f, 0.0f), offset(center, 0.0f, 5.0f), color, 1.6f);

        return;
    }

    if(name == "Visuals") {
        draw_list->AddBezierQuadratic(offset(center, -8.0f, 0.0f), offset(center, 0.0f, -8.0f), offset(center, 8.0f, 0.0f), color, 1.5f);
        draw_list->AddBezierQuadratic(offset(center, -8.0f, 0.0f), offset(center, 0.0f, 8.0f), offset(center, 8.0f, 0.0f), color, 1.5f);
        draw_list->AddCircleFilled(center, 2.3f, color);

        return;
    }

    if(name == "Utility") {
        draw_gear(draw_list, center, color);

        return;
    }

    if(name == "Configs") {
        draw_list->AddRect(offset(center, -6.0f, -6.0f), offset(center, 6.0f, 6.0f), color, 2.5f, 0, 1.4f);
        draw_list->AddLine(offset(center, -3.0f, -1.5f), offset(center, 3.0f, -1.5f), color, 1.4f);
        draw_list->AddLine(offset(center, -3.0f, 2.0f), offset(center, 1.0f, 2.0f), color, 1.4f);

        return;
    }

    draw_list->AddCircleFilled(center, 3.0f, color);
}

namespace {
const ImU32 kWhite = IM_COL32(255, 255, 255, 255);
const ImU32 kClear = IM_COL32(0, 0, 0, 0);
const float kSearchWidth = 210.0f;
const float kBadgeHeight = 24.0f;
const float kSliderWidth = 150.0f;
const float kSliderHeight = 4.0f;
const float kSettingRowHeight = 32.0f;
const float kDropdownItemHeight = 28.0f;
const float kScrollStep = 60.0f;

struct ButtonColors {
    ImU32 background;
    ImU32 border;
    ImU32 text;
};

struct NamedKey {
    int keysym;
    const char* name;
};

const NamedKey kNamedKeys[] = {
    {XK_space, "SPACE"}, {XK_Tab, "TAB"}, {XK_Return, "ENTER"}, {XK_Caps_Lock, "CAPS"},
    {XK_grave, "`"}, {XK_minus, "-"}, {XK_equal, "="}, {XK_bracketleft, "["},
    {XK_bracketright, "]"}, {XK_backslash, "\\"}, {XK_semicolon, ";"}, {XK_apostrophe, "'"},
    {XK_comma, ","}, {XK_period, "."}, {XK_slash, "/"}, {XK_BackSpace, "BACK"},
    {XK_Escape, "ESC"}, {XK_Delete, "DEL"}, {XK_Insert, "INS"}, {XK_Home, "HOME"},
    {XK_End, "END"}, {XK_Shift_R, "R-SHIFT"}, {XK_Shift_L, "L-SHIFT"},
    {XK_Control_R, "R-CTRL"}, {XK_Control_L, "L-CTRL"}, {XK_Alt_L, "L-ALT"}, {XK_Alt_R, "R-ALT"},
};

ImVec4 to_vec(ImU32 color) {
    return ImGui::ColorConvertU32ToFloat4(color);
}

ImVec2 mouse_pos() {
    return ImGui::GetIO().MousePos;
}

bool inside(ImVec2 point, ImVec2 min, ImVec2 max) {
    return point.x >= min.x && point.x < max.x && point.y >= min.y && point.y < max.y;
}

void box(ImDrawList* draw_list, ImVec2 min, ImVec2 max, ImU32 background, ImU32 border, float rounding) {
    draw_list->AddRectFilled(min, max, background, rounding);
    draw_list->AddRect(min, max, border, rounding, 0, 1.0f);
}

void hline(ImDrawList* draw_list, float from_x, float to_x, float y, ImU32 color) {
    draw_list->AddLine(ImVec2(from_x, y), ImVec2(to_x, y), color);
}

void label_centered(ImDrawList* draw_list, ImFont* font, ImVec2 min, ImVec2 max, ImU32 color, const char* text) {
    ImVec2 size = text_size(font, text);
    put_text(draw_list, font, ImVec2(min.x + (max.x - min.x - size.x) * 0.5f, min.y + (max.y - min.y - size.y) * 0.5f), color, text);
}

void empty_message(ImFont* font, float width, float top, const char* text) {
    ImVec2 cursor = ImGui::GetCursorScreenPos();
    label_centered(ImGui::GetWindowDrawList(), font, ImVec2(cursor.x, cursor.y + top), ImVec2(cursor.x + width, cursor.y + top + 20.0f), theme::dim, text);
}

void button(ImDrawList* draw_list, ImFont* font, ImVec2 min, ImVec2 max, float rounding, const ButtonColors& colors, const char* label) {
    box(draw_list, min, max, colors.background, colors.border, rounding);
    label_centered(draw_list, font, min, max, colors.text, label);
}

void accent_button(ImDrawList* draw_list, ImFont* font, ImVec2 min, ImVec2 max, bool hovered, const char* label) {
    ImU32 fill = hovered ? theme::accent_hover : theme::accent;
    button(draw_list, font, min, max, theme::frame_round, {fill, fill, kWhite}, label);
}

void plain_button(ImDrawList* draw_list, ImFont* font, ImVec2 min, ImVec2 max, bool hovered, const char* label) {
    ButtonColors colors = {
        hovered ? theme::panel_hover : theme::raised,
        hovered ? theme::border_hi : theme::border,
        hovered ? theme::text : theme::soft,
    };

    button(draw_list, font, min, max, theme::frame_round, colors, label);
}

ButtonColors faded(const ButtonColors& colors, float alpha) {
    return {with_alpha(colors.background, alpha), with_alpha(colors.border, alpha), with_alpha(colors.text, alpha)};
}

void draw_switch(ImDrawList* draw_list, ImVec2 pos, float width, float height, float progress, float hover) {
    float radius = height * 0.5f;
    ImU32 off_color = mix(theme::track, theme::border_hi, hover * 0.5f);
    draw_list->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + height), mix(off_color, theme::accent, progress), radius);

    ImVec2 knob(pos.x + radius + (width - height) * progress, pos.y + radius);
    ImU32 knob_color = mix(IM_COL32(200, 202, 214, 255), kWhite, progress);
    draw_list->AddCircleFilled(ImVec2(knob.x, knob.y + 1.0f), radius - 3.0f, IM_COL32(0, 0, 0, 50));
    draw_list->AddCircleFilled(knob, radius - 3.0f, knob_color);
}

void draw_cross(ImDrawList* draw_list, ImVec2 center, float size, ImU32 color) {
    draw_list->AddLine(ImVec2(center.x - size, center.y - size), ImVec2(center.x + size, center.y + size), color, 1.5f);
    draw_list->AddLine(ImVec2(center.x + size, center.y - size), ImVec2(center.x - size, center.y + size), color, 1.5f);
}

void open_outline(ImDrawList* draw_list, ImVec2 min, ImVec2 max, ImU32 color, float radius, bool open_bottom) {
    float edge = open_bottom ? max.y : min.y;
    float corner_y = open_bottom ? min.y + radius : max.y - radius;
    float arc_mid = open_bottom ? IM_PI * 1.5f : IM_PI * 0.5f;
    float arc_end = open_bottom ? IM_PI * 2.0f : 0.0f;

    draw_list->PathLineTo(ImVec2(min.x + 0.5f, edge));
    draw_list->PathArcTo(ImVec2(min.x + radius, corner_y), radius - 0.5f, IM_PI, arc_mid);
    draw_list->PathArcTo(ImVec2(max.x - radius, corner_y), radius - 0.5f, arc_mid, arc_end);
    draw_list->PathLineTo(ImVec2(max.x - 0.5f, edge));
    draw_list->PathStroke(color, 0, 1.0f);
}

std::string bind_label(bool binding, int keybind, const char* waiting_text) {
    if(binding) {
        return waiting_text;
    }

    if(keybind == 0) {
        return "Bind";
    }

    if(keybind >= XK_a && keybind <= XK_z) {
        return std::string(1, static_cast<char>('A' + keybind - XK_a));
    }

    if((keybind >= XK_A && keybind <= XK_Z) || (keybind >= XK_0 && keybind <= XK_9)) {
        return std::string(1, static_cast<char>(keybind));
    }

    if(keybind >= XK_F1 && keybind <= XK_F12) {
        return "F" + std::to_string(keybind - XK_F1 + 1);
    }

    auto named = std::find_if(std::begin(kNamedKeys), std::end(kNamedKeys), [&](const NamedKey& key) {
        return key.keysym == keybind;
    });

    return named == std::end(kNamedKeys) ? "?" : named->name;
}

int enabled_count(const std::vector<Module*>& modules) {
    return static_cast<int>(std::count_if(modules.begin(), modules.end(), [](const Module* module) {
        return module->enabled;
    }));
}

bool setting_visible(Module* module, const Setting& setting) {
    Setting* parent = setting.visible_if.empty() ? nullptr : module->setting(setting.visible_if);

    if(!parent) {
        return true;
    }

    if(parent->type == SettingType::Mode) {
        return setting.visible_mode < 0 || parent->mode_index == setting.visible_mode;
    }

    return parent->type != SettingType::Toggle || parent->bool_val;
}

void styled_input(const char* id, const char* hint, char* buffer, size_t size, float width, ImVec2 padding) {
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, theme::frame_round);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, padding);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, kClear);
    ImGui::PushStyleColor(ImGuiCol_Text, to_vec(theme::text));
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, to_vec(theme::dim));

    ImGui::SetNextItemWidth(width);
    ImGui::InputTextWithHint(id, hint, buffer, size);

    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar(2);
}

float slider_progress(const Setting& setting, float value) {
    return std::clamp((value - setting.min_val) / (setting.max_val - setting.min_val), 0.0f, 1.0f);
}

int nearer_knob(float mouse_x, float low_x, float high_x) {
    float to_low = std::fabs(mouse_x - low_x);
    float to_high = std::fabs(mouse_x - high_x);

    if(to_low == to_high) {
        return mouse_x <= low_x ? 0 : 1;
    }

    return to_low < to_high ? 0 : 1;
}

void draw_knob(ImDrawList* draw_list, ImVec2 knob, bool halo, bool strong) {
    if(halo) {
        draw_list->AddCircleFilled(knob, 11.0f, IM_COL32(99, 102, 241, strong ? 60 : 35));
    }

    draw_list->AddCircleFilled(ImVec2(knob.x, knob.y + 1.0f), 6.5f, IM_COL32(0, 0, 0, 60));
    draw_list->AddCircleFilled(knob, 6.5f, kWhite);
    draw_list->AddCircle(knob, 6.5f, theme::accent, 0, 1.5f);
}

float gui_setting(const char* name, float fallback) {
    Module* module = ModuleManager::instance().find("GUI");
    Setting* setting = module ? module->setting(name) : nullptr;

    return setting ? setting->float_val : fallback;
}

struct Zoom {
    ImVec2 center;
    float open;
    float scale;
};

void scale_rect(ImVec4& rect, ImVec2 pivot, float scale) {
    rect = ImVec4(pivot.x + (rect.x - pivot.x) * scale, pivot.y + (rect.y - pivot.y) * scale, pivot.x + (rect.z - pivot.x) * scale, pivot.y + (rect.w - pivot.y) * scale);
}

void zoom_list(ImDrawList* list, int start, const Zoom& zoom) {
    scale_vertices(list, start, zoom.center, zoom.open);
    scale_vertices(list, start, ImVec2(0.0f, 0.0f), zoom.scale);
}

void zoom_window(ImGuiWindow* window, const Zoom& zoom) {
    zoom_list(window->DrawList, 0, zoom);

    for(ImDrawCmd& cmd : window->DrawList->CmdBuffer) {
        scale_rect(cmd.ClipRect, zoom.center, zoom.open);
        scale_rect(cmd.ClipRect, ImVec2(0.0f, 0.0f), zoom.scale);
    }
}

void zoom_gui(const Zoom& zoom) {
    ImGuiWindow* root = ImGui::FindWindowByName("##wraith_main");

    if((zoom.open == 1.0f && zoom.scale == 1.0f) || !root) {
        return;
    }

    for(ImGuiWindow* window : ImGui::GetCurrentContext()->Windows) {
        if(window->RootWindow == root && window->Active) {
            zoom_window(window, zoom);
        }
    }
}

ImFont* add_font(ImFontAtlas* atlas, const unsigned char* data, unsigned int size, float pixels) {
    ImFontConfig config;
    config.OversampleH = 3;
    config.OversampleV = 2;
    config.FontDataOwnedByAtlas = false;

    return atlas->AddFontFromMemoryTTF(const_cast<unsigned char*>(data), static_cast<int>(size), pixels, &config);
}
}

Gui& Gui::instance() {
    static Gui gui;

    return gui;
}

void Gui::reset() {
    *this = Gui();
}

void Gui::set_visible(bool show) {
    if(visible == show) {
        return;
    }

    visible = show;

    if(show) {
        ConfigManager::instance().refresh_profiles();
    }

    wraith_log << "[Wraith] GUI " << (show ? "opened" : "closed") << std::endl;
}

void Gui::apply_theme() {
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 0.0f;
    style.FrameRounding = theme::frame_round;
    style.ScrollbarRounding = 6.0f;
    style.WindowBorderSize = 0.0f;
    style.ChildBorderSize = 0.0f;
    style.WindowPadding = ImVec2(0, 0);
    style.FramePadding = ImVec2(12, 8);
    style.ItemSpacing = ImVec2(8, 6);
    style.ItemInnerSpacing = ImVec2(6, 4);
    style.ScrollbarSize = 5.0f;
    style.CircleTessellationMaxError = 0.15f;

    ImVec4* colors = style.Colors;
    colors[ImGuiCol_WindowBg] = to_vec(kClear);
    colors[ImGuiCol_ChildBg] = to_vec(kClear);
    colors[ImGuiCol_Text] = to_vec(theme::text);
    colors[ImGuiCol_TextSelectedBg] = to_vec(IM_COL32(99, 102, 241, 90));
    colors[ImGuiCol_ScrollbarBg] = to_vec(kClear);
    colors[ImGuiCol_ScrollbarGrab] = to_vec(theme::track);
    colors[ImGuiCol_ScrollbarGrabHovered] = to_vec(theme::border_hi);
    colors[ImGuiCol_ScrollbarGrabActive] = to_vec(theme::accent);

    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    font_main = add_font(atlas, quicksand_medium_ttf, quicksand_medium_ttf_size, 15.0f);
    font_small = add_font(atlas, quicksand_medium_ttf, quicksand_medium_ttf_size, 12.5f);
    font_bold = add_font(atlas, quicksand_bold_ttf, quicksand_bold_ttf_size, 15.0f);
    font_title = add_font(atlas, quicksand_bold_ttf, quicksand_bold_ttf_size, 20.0f);
    font_nametag = atlas->AddFontFromMemoryCompressedBase85TTF(barlow_bold_compressed_data_base85, 36.0f);
}

void Gui::set_position(ImVec2 pos) {
    window_pos = pos;
    window_placed = true;
    ui_scale = gui_setting("Scale", 100.0f) / 100.0f;
}

void Gui::smooth_scroll(float& target) {
    float wheel = ImGui::IsWindowHovered() ? ImGui::GetIO().MouseWheel : 0.0f;
    bool dragging = ImGui::GetActiveID() == ImGui::GetWindowScrollbarID(ImGui::GetCurrentWindow(), ImGuiAxis_Y);
    target = dragging ? ImGui::GetScrollY() : target - wheel * kScrollStep;
    target = std::clamp(target, 0.0f, ImGui::GetScrollMaxY());
    ImGui::SetScrollY(animate(ImGui::GetScrollY(), target, 18.0f));
}

void Gui::update_scale() {
    float wanted = gui_setting("Scale", 100.0f) / 100.0f;

    if(active_slider || wanted == ui_scale) {
        return;
    }

    ImVec2 half(theme::win_w * 0.5f, theme::win_h * 0.5f);
    ImVec2 center((window_pos.x + half.x) * ui_scale, (window_pos.y + half.y) * ui_scale);
    window_pos = ImVec2(center.x / wanted - half.x, center.y / wanted - half.y);
    ui_scale = wanted;
}

void Gui::render() {
    ModuleManager& manager = ModuleManager::instance();
    ConfigManager& config = ConfigManager::instance();
    for(Module& module : manager.all()) {
        if(module.render) {
            module.render(module);
        }
    }

    Input& input = Input::instance();
    ImGuiIO& io = ImGui::GetIO();
    bool soft_cursor = visible && input.system_cursor_hidden(Game::instance().env());
    io.MouseDrawCursor = false;

    if(!visible) {
        open_alpha = 0.0f;
        open_scale = 0.95f;
        clicked = false;

        return;
    }

    clicked = input.raw_mouse_clicked(0);
    int pressed_key = is_binding() ? input.last_key_pressed() : 0;
    int new_bind = pressed_key == XK_Escape || pressed_key == XK_BackSpace ? 0 : pressed_key;
    bool bind_module = pressed_key != 0 && binding_module;
    bool bind_profile = pressed_key != 0 && !binding_module && !binding_profile.empty();

    if(bind_module) {
        binding_module->keybind = new_bind;
        binding_module = nullptr;
    }

    if(bind_profile) {
        config.set_profile_bind(binding_profile, new_bind);
        binding_profile.clear();
    }

    open_alpha = animate(open_alpha, 1.0f, 14.0f);
    open_scale = animate(open_scale, 1.0f, 12.0f);
    update_scale();

    ImVec2 display(io.DisplaySize.x / ui_scale, io.DisplaySize.y / ui_scale);
    ImVec2 size(theme::win_w, theme::win_h);
    float dim = gui_setting("Background Dim", 45.0f) / 100.0f;
    ImDrawList* backdrop = ImGui::GetBackgroundDrawList();
    backdrop->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(0, 0, 0, static_cast<int>(255.0f * dim * open_alpha)));

    dragging_window = dragging_window && input.raw_mouse_down(0);

    if(dragging_window) {
        window_pos = ImVec2(io.MousePos.x - drag_offset.x, io.MousePos.y - drag_offset.y);
    }

    if(!window_placed) {
        window_pos = ImVec2((display.x - size.x) * 0.5f, (display.y - size.y) * 0.5f);
        window_placed = true;
    }

    window_pos.x = std::clamp(window_pos.x, 0.0f, std::max(0.0f, display.x - size.x));
    window_pos.y = std::clamp(window_pos.y, 0.0f, std::max(0.0f, display.y - size.y));

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove;

    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, open_alpha);
    ImGui::SetNextWindowPos(window_pos);
    ImGui::SetNextWindowSize(size);
    ImGui::Begin("##wraith_main", nullptr, flags);

    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    ImVec2 mouse = mouse_pos();
    ImVec2 pos = ImGui::GetWindowPos();
    ImVec2 window_size = ImGui::GetWindowSize();
    ImVec2 max(pos.x + window_size.x, pos.y + window_size.y);
    float sidebar_right = pos.x + theme::sidebar_w;

    int shadow_start = backdrop->VtxBuffer.Size;
    draw_shadow(backdrop, pos, max, theme::window_round, 30.0f, 0.55f * open_alpha);
    draw_list->AddRectFilled(pos, max, theme::bg, theme::window_round);
    draw_list->AddRectFilled(pos, ImVec2(sidebar_right, max.y), theme::sidebar, theme::window_round, ImDrawFlags_RoundCornersLeft);
    draw_list->AddLine(ImVec2(sidebar_right, pos.y), ImVec2(sidebar_right, max.y), theme::border);

    float search_width = configs_tab ? 0.0f : kSearchWidth;
    ImVec2 handle_max(max.x - theme::content_pad - search_width - 8.0f, pos.y + theme::header_h);

    if(!dragging_window && clicked && inside(mouse, pos, handle_max)) {
        dragging_window = true;
        drag_offset = ImVec2(mouse.x - pos.x, mouse.y - pos.y);
    }

    std::vector<std::string> categories = manager.categories();
    const float list_top = 100.0f;
    const float step = theme::side_item_h + 4.0f;
    float configs_top = list_top + categories.size() * step + 20.0f;
    float item_x = pos.x + 10.0f;

    ImVec2 title_size = text_size(font_title, "Wraith");
    put_text(draw_list, font_title, ImVec2(pos.x + 16.0f, pos.y + 18.0f + (30.0f - title_size.y) * 0.5f), theme::text, "Wraith");
    put_text(draw_list, font_small, ImVec2(pos.x + 18.0f, pos.y + 80.0f), theme::dim, "MODULES");

    float highlight_target = configs_tab ? configs_top : list_top + selected_category * step;
    highlight_y = highlight_y < 0.0f ? highlight_target : animate(highlight_y, highlight_target, 16.0f);
    ImVec2 highlight_min(pos.x + 10.0f, pos.y + highlight_y);
    ImVec2 highlight_max(pos.x + theme::sidebar_w - 10.0f, highlight_min.y + theme::side_item_h);
    draw_list->AddRectFilled(highlight_min, highlight_max, theme::accent_soft, theme::frame_round);
    draw_list->AddRectFilled(ImVec2(highlight_min.x, highlight_min.y + 9.0f), ImVec2(highlight_min.x + 3.0f, highlight_max.y - 9.0f), theme::accent, 2.0f);

    for(size_t i = 0; i < categories.size(); i++) {
        bool active = !configs_tab && selected_category == static_cast<int>(i);
        int enabled = enabled_count(manager.modules_in(categories[i]));

        if(draw_side_item(draw_list, categories[i], ImVec2(item_x, pos.y + list_top + i * step), active, enabled)) {
            selected_category = static_cast<int>(i);
            configs_tab = false;
        }
    }

    hline(draw_list, pos.x + 18.0f, pos.x + theme::sidebar_w - 18.0f, pos.y + configs_top - 12.0f, theme::border);

    if(draw_side_item(draw_list, "Configs", ImVec2(item_x, pos.y + configs_top), configs_tab, 0)) {
        configs_tab = true;
    }

    ImVec2 unload_min(item_x, pos.y + window_size.y - 44.0f);
    ImVec2 unload_max(unload_min.x + theme::sidebar_w - 20.0f, unload_min.y + 32.0f);
    bool unload_hovered = inside(mouse, unload_min, unload_max);
    ButtonColors unload_colors = {
        unload_hovered ? theme::red_fill : theme::red_soft,
        unload_hovered ? theme::red_fill : IM_COL32(248, 113, 113, 50),
        unload_hovered ? kWhite : theme::red,
    };

    button(draw_list, font_main, unload_min, unload_max, theme::frame_round, unload_colors, "Unload");
    unload_requested = unload_requested || (unload_hovered && clicked);

    std::string category = selected_category < static_cast<int>(categories.size()) ? categories[selected_category] : "";
    std::vector<Module*> modules = manager.modules_in(category);
    const std::vector<std::string>& profiles = config.list_profiles();
    std::string title = configs_tab ? "Configs" : category;
    std::string module_count = std::to_string(modules.size()) + " modules  \xC2\xB7  " + std::to_string(enabled_count(modules)) + " enabled";
    std::string subtitle = configs_tab ? std::to_string(profiles.size()) + " saved profiles" : module_count;

    float header_width = window_size.x - theme::sidebar_w;
    put_text(draw_list, font_title, ImVec2(sidebar_right + theme::content_pad + 2.0f, pos.y + 15.0f), theme::text, title.c_str());
    put_text(draw_list, font_small, ImVec2(sidebar_right + theme::content_pad + 2.0f, pos.y + 41.0f), theme::muted, subtitle.c_str());

    const float search_height = 32.0f;
    ImVec2 search_min(sidebar_right + header_width - theme::content_pad - kSearchWidth, pos.y + 17.0f);
    ImVec2 search_max(search_min.x + kSearchWidth, search_min.y + search_height);
    bool has_search = !configs_tab && search_text[0] != '\0';
    ImVec2 clear_center(search_max.x - 15.0f, search_min.y + search_height * 0.5f);
    bool clear_hovered = has_search && inside(mouse, ImVec2(clear_center.x - 9.0f, clear_center.y - 9.0f), ImVec2(clear_center.x + 9.0f, clear_center.y + 9.0f));

    if(!configs_tab) {
        ImVec2 glass(search_min.x + 15.0f, search_min.y + search_height * 0.5f);
        box(draw_list, search_min, search_max, theme::sunken, inside(mouse, search_min, search_max) ? theme::border_hi : theme::border, theme::frame_round);
        draw_list->AddCircle(ImVec2(glass.x - 1.0f, glass.y - 1.0f), 4.5f, theme::dim, 0, 1.5f);
        draw_list->AddLine(ImVec2(glass.x + 2.3f, glass.y + 2.3f), ImVec2(glass.x + 5.5f, glass.y + 5.5f), theme::dim, 1.5f);
        ImGui::SetCursorScreenPos(ImVec2(search_min.x + 26.0f, search_min.y + 1.0f));
        styled_input("##search", "Search...", search_text, sizeof(search_text), kSearchWidth - 30.0f - (has_search ? 24.0f : 0.0f), ImVec2(6, 7));
    }

    if(has_search) {
        draw_cross(draw_list, clear_center, 3.5f, clear_hovered ? theme::text : theme::dim);
    }

    if(clear_hovered && clicked) {
        std::memset(search_text, 0, sizeof(search_text));
    }

    hline(draw_list, sidebar_right, sidebar_right + header_width, pos.y + theme::header_h, theme::border);

    float content_width = window_size.x - theme::sidebar_w - theme::content_pad * 2.0f + 10.0f;
    float content_top = theme::header_h + 14.0f;
    float configs_width = content_width - 10.0f;
    ImGui::SetCursorPos(ImVec2(theme::sidebar_w + theme::content_pad, content_top));
    ImGui::BeginChild("##content", ImVec2(content_width, window_size.y - content_top - 10.0f), false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    std::string search = search_text;
    std::transform(search.begin(), search.end(), search.begin(), ::tolower);
    std::vector<Module*> listed;

    for(Module* module : modules) {
        std::string name = module->name;
        std::transform(name.begin(), name.end(), name.begin(), ::tolower);

        if(!configs_tab && name.find(search) != std::string::npos) {
            listed.push_back(module);
        }
    }

    if(!configs_tab) {
        ImGui::BeginChild("##cards", ImVec2(content_width, ImGui::GetContentRegionAvail().y), false, ImGuiWindowFlags_NoScrollWithMouse);
        smooth_scroll(cards_scroll);
    }

    for(Module* module : listed) {
        draw_module_card(module, content_width);
    }

    if(!configs_tab && listed.empty()) {
        empty_message(font_main, content_width - 10.0f, 40.0f, "No modules match your search");
    }

    if(!configs_tab) {
        ImGui::EndChild();
    }

    if(configs_tab) {
        const float save_width = 96.0f;
        const float row_height = 34.0f;
        float input_width = configs_width - save_width - 10.0f;
        ImVec2 input_min = ImGui::GetCursorScreenPos();
        ImVec2 input_max(input_min.x + input_width, input_min.y + row_height);
        ImVec2 save_min(input_max.x + 10.0f, input_min.y);
        ImVec2 save_max(save_min.x + save_width, input_max.y);
        bool save_hovered = inside(mouse, save_min, save_max);

        box(draw_list, input_min, input_max, theme::sunken, inside(mouse, input_min, input_max) ? theme::border_hi : theme::border, theme::frame_round);
        ImGui::SetCursorScreenPos(ImVec2(input_min.x + 4.0f, input_min.y + 1.0f));
        styled_input("##profile_name", "New profile name...", new_profile_name, sizeof(new_profile_name), input_width - 8.0f, ImVec2(8, 8));
        accent_button(draw_list, font_bold, save_min, save_max, save_hovered, "Save");

        if(save_hovered && clicked && new_profile_name[0] != '\0') {
            config.save(new_profile_name);
            std::memset(new_profile_name, 0, sizeof(new_profile_name));
        }

        ImGui::SetCursorScreenPos(ImVec2(input_min.x, input_max.y));
        ImGui::Dummy(ImVec2(configs_width, 0));
        ImGui::Dummy(ImVec2(0, 10));

        ImVec2 folder_min = ImGui::GetCursorScreenPos();
        ImVec2 folder_max(folder_min.x + configs_width, folder_min.y + 30.0f);
        bool folder_hovered = inside(mouse, folder_min, folder_max);
        ButtonColors folder_colors = {
            folder_hovered ? theme::panel_hover : theme::sunken,
            folder_hovered ? theme::border_hi : theme::border,
            folder_hovered ? theme::text : theme::soft,
        };

        button(draw_list, font_main, folder_min, folder_max, theme::frame_round, folder_colors, "Open Folder");
        ImGui::SetCursorScreenPos(ImVec2(folder_min.x, folder_max.y));

        if(folder_hovered && clicked) {
            config.open_profiles_folder();
        }

        ImGui::Dummy(ImVec2(configs_width, 12));
        ImGui::BeginChild("##profiles", ImVec2(configs_width + 10.0f, ImGui::GetContentRegionAvail().y), false, ImGuiWindowFlags_NoScrollWithMouse);
        smooth_scroll(profiles_scroll);

        if(profiles.empty()) {
            empty_message(font_main, configs_width, 30.0f, "No saved profiles yet, name one above");
        }
    }

    ImDrawList* profiles_draw_list = ImGui::GetWindowDrawList();
    const float profile_height = 50.0f;
    const float profile_button_width = 58.0f;
    const float profile_button_height = 28.0f;
    bool removed = false;

    for(size_t i = 0; configs_tab && !removed && i < profiles.size(); i++) {
        const std::string& profile = profiles[i];
        bool is_loaded = profile == config.current();
        bool is_default = profile == "default";
        bool binding = binding_profile == profile;
        ImVec2 card_min = ImGui::GetCursorScreenPos();
        ImVec2 card_max(card_min.x + configs_width, card_min.y + profile_height);
        bool card_hovered = inside(mouse, card_min, card_max);
        std::time_t modified = config.profile_modified(profile);
        std::tm* local = modified > 0 ? std::localtime(&modified) : nullptr;
        char modified_text[48] = {};

        if(local) {
            std::strftime(modified_text, sizeof(modified_text), "Last modified %b %d, %Y", local);
        }

        ImGui::PushID(profile.c_str());
        ImU32 card_border = is_loaded ? theme::accent_line : (card_hovered ? theme::border_hi : theme::border);
        float text_x = card_min.x + 16.0f;
        ImVec2 name_size = text_size(font_bold, profile.c_str());
        box(profiles_draw_list, card_min, card_max, card_hovered ? theme::panel_hover : theme::panel, card_border, theme::card_rounding);
        put_text(profiles_draw_list, font_bold, ImVec2(text_x, card_min.y + 8.0f), is_loaded ? theme::text : theme::soft, profile.c_str());
        put_text(profiles_draw_list, font_small, ImVec2(text_x, card_min.y + 29.0f), theme::dim, is_default ? "Contains the default configuration" : modified_text);

        if(is_loaded) {
            ImVec2 tag_min(text_x + name_size.x + 10.0f, card_min.y + 7.0f);
            ImVec2 tag_max(tag_min.x + 52.0f, tag_min.y + 18.0f);
            box(profiles_draw_list, tag_min, tag_max, theme::green_soft, IM_COL32(74, 222, 128, 90), 9.0f);
            label_centered(profiles_draw_list, font_small, tag_min, tag_max, theme::green, "Active");
        }

        float button_y = card_min.y + 11.0f;
        float button_bottom = button_y + profile_button_height;
        ImVec2 delete_min(card_max.x - 39.0f, button_y);
        ImVec2 delete_max(delete_min.x + 28.0f, button_bottom);
        ImVec2 save_min(delete_min.x - profile_button_width - 6.0f, button_y);
        ImVec2 save_max(save_min.x + profile_button_width, button_bottom);
        ImVec2 load_min(save_min.x - profile_button_width - 6.0f, button_y);
        ImVec2 load_max(load_min.x + profile_button_width, button_bottom);
        ImVec2 bind_min(load_min.x - profile_button_width - 6.0f, button_y);
        ImVec2 bind_max(bind_min.x + profile_button_width, button_bottom);
        bool delete_hovered = !is_default && inside(mouse, delete_min, delete_max);
        bool save_hovered = !is_default && inside(mouse, save_min, save_max);
        bool load_hovered = inside(mouse, load_min, load_max);
        bool bind_hovered = inside(mouse, bind_min, bind_max);
        ImU32 cross_color = is_default ? theme::border_hi : (delete_hovered ? theme::red : theme::dim);
        std::string bind_text = bind_label(binding, config.profile_bind(profile), "...");

        if(delete_hovered) {
            profiles_draw_list->AddRectFilled(delete_min, delete_max, theme::red_soft, 6.0f);
        }

        draw_cross(profiles_draw_list, ImVec2(delete_min.x + 14.0f, button_y + profile_button_height * 0.5f), 4.0f, cross_color);

        if(is_default) {
            button(profiles_draw_list, font_small, save_min, save_max, theme::frame_round, {theme::panel, theme::border, theme::dim}, "Save");
        }

        if(!is_default) {
            plain_button(profiles_draw_list, font_small, save_min, save_max, save_hovered, "Save");
        }

        accent_button(profiles_draw_list, font_small, load_min, load_max, load_hovered, "Load");
        plain_button(profiles_draw_list, font_small, bind_min, bind_max, bind_hovered || binding, bind_text.c_str());
        ImGui::Dummy(ImVec2(configs_width, profile_height + 8.0f));
        ImGui::PopID();

        if(clicked && save_hovered) {
            config.save(profile);
        }

        if(clicked && load_hovered) {
            config.load(profile);
        }

        if(clicked && bind_hovered) {
            binding_profile = binding ? std::string() : profile;
            binding_module = nullptr;
        }

        removed = clicked && delete_hovered;

        if(removed) {
            config.remove(profile);
            binding_profile.clear();
        }
    }

    if(configs_tab) {
        ImGui::EndChild();
    }

    ImGui::EndChild();
    draw_list->AddRect(pos, max, theme::border, theme::window_round);
    ImGui::End();
    ImGui::PopStyleVar();

    Zoom zoom = {ImVec2((pos.x + max.x) * 0.5f, (pos.y + max.y) * 0.5f), open_scale, ui_scale};
    zoom_list(backdrop, shadow_start, zoom);
    zoom_gui(zoom);

    if(soft_cursor) {
        ImVec2 real(io.MousePos.x * ui_scale, io.MousePos.y * ui_scale);
        ImGui::RenderMouseCursor(real, 1.0f, ImGui::GetMouseCursor(), IM_COL32_WHITE, IM_COL32_BLACK, IM_COL32(0, 0, 0, 48));
    }
}

bool Gui::draw_side_item(ImDrawList* draw_list, const std::string& label, ImVec2 pos, bool active, int enabled_count) {
    ImVec2 max(pos.x + theme::sidebar_w - 20.0f, pos.y + theme::side_item_h);
    bool hovered = inside(mouse_pos(), pos, max);
    float mid_y = pos.y + theme::side_item_h * 0.5f;

    if(!active && hovered) {
        draw_list->AddRectFilled(pos, max, IM_COL32(255, 255, 255, 8), theme::frame_round);
    }

    ImU32 icon_color = active ? theme::accent_text : (hovered ? theme::soft : theme::muted);
    ImU32 text_color = active ? theme::text : (hovered ? theme::soft : theme::muted);
    draw_category_icon(draw_list, label, ImVec2(pos.x + 20.0f, mid_y), icon_color);

    ImFont* font = active ? font_bold : font_main;
    ImVec2 label_size = text_size(font, label.c_str());
    put_text(draw_list, font, ImVec2(pos.x + 38.0f, mid_y - label_size.y * 0.5f), text_color, label.c_str());

    if(enabled_count <= 0) {
        return hovered && clicked;
    }

    std::string count = std::to_string(enabled_count);
    float pill_width = std::max(text_size(font_small, count.c_str()).x + 12.0f, 20.0f);
    ImVec2 pill_min(max.x - pill_width - 8.0f, mid_y - 9.0f);
    ImVec2 pill_max(max.x - 8.0f, mid_y + 9.0f);

    draw_list->AddRectFilled(pill_min, pill_max, active ? theme::accent : theme::raised, 9.0f);
    label_centered(draw_list, font_small, pill_min, pill_max, active ? kWhite : theme::soft, count.c_str());

    return hovered && clicked;
}

void Gui::draw_module_card(Module* module, float width) {
    ImGui::PushID(module->name.c_str());

    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    ImVec2 mouse = mouse_pos();
    float card_width = width - 10.0f;
    bool binding = binding_module == module;
    bool has_bind = module->keybind != 0;
    std::string bind_text = bind_label(binding, module->keybind, "Press a key");

    ImVec2 card_min = ImGui::GetCursorScreenPos();
    ImVec2 card_max(card_min.x + card_width, card_min.y + theme::card_h);
    bool has_settings = !module->settings.empty();
    bool shows_toggle = !module->bind_only;
    ImVec2 toggle_pos(card_max.x - theme::toggle_w - 14.0f, card_min.y + (theme::card_h - theme::toggle_h) * 0.5f);
    float row_y = card_min.y + (theme::card_h - kBadgeHeight) * 0.5f;
    float right = shows_toggle ? toggle_pos.x - 12.0f : card_max.x - 14.0f;
    ImVec2 gear_min(right - 24.0f, row_y);
    ImVec2 gear_max(right, row_y + kBadgeHeight);
    right = has_settings ? gear_min.x - 6.0f : right;

    float badge_width = std::max(text_size(font_small, bind_text.c_str()).x + 18.0f, 44.0f);
    ImVec2 badge_min(right - badge_width, row_y);
    ImVec2 badge_max(right, row_y + kBadgeHeight);
    ImVec2 hold_max(badge_min.x - 6.0f, row_y + kBadgeHeight);
    ImVec2 hold_min(hold_max.x - text_size(font_small, "Hold").x - 18.0f, row_y);

    bool hovered = inside(mouse, card_min, card_max);
    bool on_gear = has_settings && inside(mouse, gear_min, gear_max);
    bool on_badge = inside(mouse, badge_min, badge_max);
    bool on_hold = has_bind && inside(mouse, hold_min, hold_max);
    bool body_click = clicked && hovered && !on_badge && !on_gear && !on_hold;

    if(hovered && has_settings && Input::instance().raw_mouse_clicked(1)) {
        module->settings_open = !module->settings_open;
    }

    if(body_click && shows_toggle && !module->held_by_bind()) {
        module->enabled = !module->enabled;
    }

    if((body_click && !shows_toggle && has_settings) || (clicked && on_gear)) {
        module->settings_open = !module->settings_open;
    }

    if(clicked && on_badge) {
        binding_module = binding ? nullptr : module;
    }

    if(clicked && on_hold) {
        module->hold_bind = !module->hold_bind;
    }

    if(clicked && on_hold && module->held_by_bind()) {
        module->enabled = false;
    }

    module->hover_anim = animate(module->hover_anim, hovered ? 1.0f : 0.0f, 14.0f);
    module->toggle_anim = animate(module->toggle_anim, module->enabled ? 1.0f : 0.0f, 14.0f);
    module->settings_anim = animate(module->settings_anim, module->settings_open ? 1.0f : 0.0f, 16.0f);

    bool settings_showing = module->settings_anim > 0.01f;
    bool attached = has_settings && settings_showing;
    ImU32 border = mix(mix(theme::border, theme::border_hi, module->hover_anim), theme::accent_line, module->toggle_anim);
    ImU32 fill = mix(mix(theme::panel, theme::panel_hover, module->hover_anim), theme::accent, module->toggle_anim * 0.07f);
    draw_list->AddRectFilled(card_min, card_max, fill, theme::card_rounding, attached ? ImDrawFlags_RoundCornersTop : ImDrawFlags_RoundCornersAll);

    if(attached) {
        open_outline(draw_list, card_min, card_max, border, theme::card_rounding, true);
    }

    if(!attached) {
        draw_list->AddRect(card_min, card_max, border, theme::card_rounding, 0, 1.0f);
    }

    if(module->toggle_anim > 0.01f) {
        float mid_y = card_min.y + theme::card_h * 0.5f;
        draw_list->AddRectFilled(ImVec2(card_min.x, mid_y - 12.0f), ImVec2(card_min.x + 3.0f, mid_y + 12.0f), with_alpha(theme::accent, module->toggle_anim), 2.0f, ImDrawFlags_RoundCornersRight);
    }

    float text_x = card_min.x + theme::card_pad_x;
    float max_text_width = (has_bind ? hold_min.x : badge_min.x) - 10.0f - text_x;
    std::string name = fit_text(font_bold, module->name, max_text_width);
    std::string description = fit_text(font_small, module->description, max_text_width);
    put_text(draw_list, font_bold, ImVec2(text_x, card_min.y + 11.0f), mix(theme::soft, theme::text, module->toggle_anim), name.c_str());
    put_text(draw_list, font_small, ImVec2(text_x, card_min.y + 32.0f), theme::muted, description.c_str());

    if(has_settings) {
        ImU32 gear_background = module->settings_open ? theme::accent_soft : (on_gear ? theme::raised : kClear);
        ImU32 gear_color = module->settings_open ? theme::accent_text : (on_gear ? theme::text : theme::muted);
        draw_list->AddRectFilled(gear_min, gear_max, gear_background, 6.0f);
        draw_gear(draw_list, ImVec2(gear_min.x + 12.0f, gear_min.y + 12.0f), gear_color);
    }

    float badge_alpha = has_bind || binding ? 1.0f : module->hover_anim;
    ButtonColors badge_colors = {theme::sunken, on_badge ? theme::border_hi : theme::border, on_badge ? theme::muted : theme::dim};
    ButtonColors hold_colors = {theme::sunken, on_hold ? theme::border_hi : theme::border, on_hold ? theme::soft : theme::dim};

    if(has_bind) {
        badge_colors = {theme::raised, on_badge ? theme::accent_line : theme::border_hi, on_badge ? theme::text : theme::soft};
    }

    if(binding) {
        badge_colors = {theme::accent_soft, theme::accent, theme::accent_text};
    }

    if(module->hold_bind) {
        hold_colors = {theme::accent_soft, theme::accent, theme::accent_text};
    }

    if(badge_alpha > 0.01f) {
        button(draw_list, font_small, badge_min, badge_max, 6.0f, faded(badge_colors, badge_alpha), bind_text.c_str());
    }

    if(has_bind && badge_alpha > 0.01f) {
        button(draw_list, font_small, hold_min, hold_max, 6.0f, faded(hold_colors, badge_alpha), "Hold");
    }

    if(shows_toggle) {
        draw_switch(draw_list, toggle_pos, theme::toggle_w, theme::toggle_h, module->toggle_anim, module->hover_anim);
    }

    ImGui::Dummy(ImVec2(card_width, theme::card_h + (attached ? 0.0f : theme::card_gap)));

    if(!settings_showing) {
        ImGui::PopID();

        return;
    }

    const float padding_y = 6.0f;
    float dropdown_height = 0.0f;
    int visible_count = 0;
    int last_visible = -1;

    for(size_t i = 0; i < module->settings.size(); i++) {
        const Setting& setting = module->settings[i];
        bool dropdown_open = &setting == open_dropdown && setting.type == SettingType::Mode;
        dropdown_height = dropdown_open ? setting.modes.size() * kDropdownItemHeight + 8.0f : dropdown_height;

        if(setting_visible(module, setting)) {
            visible_count++;
            last_visible = static_cast<int>(i);
        }
    }

    float shown_height = (visible_count * kSettingRowHeight + padding_y * 2.0f + dropdown_height) * module->settings_anim;
    ImVec2 panel_min = ImGui::GetCursorScreenPos();
    panel_min.y -= ImGui::GetStyle().ItemSpacing.y;
    ImVec2 panel_max(panel_min.x + card_width, panel_min.y + shown_height);
    ImU32 panel_fill = mix(mix(theme::panel, theme::accent, module->toggle_anim * 0.07f), theme::sunken, 0.45f);

    draw_list->AddRectFilled(panel_min, panel_max, panel_fill, theme::card_rounding, ImDrawFlags_RoundCornersBottom);
    open_outline(draw_list, panel_min, panel_max, border, theme::card_rounding, false);
    hline(draw_list, panel_min.x + 1.0f, panel_max.x - 1.0f, panel_min.y, IM_COL32(255, 255, 255, 10));
    draw_list->PushClipRect(panel_min, panel_max, true);

    float row_top = panel_min.y + padding_y;
    float label_x = panel_min.x + theme::card_pad_x;
    float right_x = panel_max.x - 14.0f;

    for(size_t i = 0; i < module->settings.size(); i++) {
        Setting& setting = module->settings[i];

        if(!setting_visible(module, setting)) {
            continue;
        }

        ImGui::PushID(setting.name.c_str());
        draw_setting_row(setting, label_x, right_x, row_top);
        ImGui::PopID();
        row_top += kSettingRowHeight + (&setting == open_dropdown ? dropdown_height : 0.0f);

        if(static_cast<int>(i) < last_visible) {
            hline(draw_list, label_x, right_x, row_top - 1.0f, IM_COL32(255, 255, 255, 8));
        }
    }

    draw_list->PopClipRect();
    ImGui::SetCursorScreenPos(panel_min);
    ImGui::Dummy(ImVec2(card_width, shown_height + theme::card_gap));
    ImGui::PopID();
}

void Gui::draw_setting_row(Setting& setting, float label_x, float right_x, float y) {
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    ImVec2 mouse = mouse_pos();
    ImVec2 label_size = text_size(font_small, setting.name.c_str());
    put_text(draw_list, font_small, ImVec2(label_x, y + (kSettingRowHeight - label_size.y) * 0.5f), theme::soft, setting.name.c_str());

    if(setting.type == SettingType::Toggle) {
        ImVec2 switch_min(right_x - 28.0f, y + 8.0f);
        ImVec2 switch_max(right_x, switch_min.y + 16.0f);
        bool hovered = inside(mouse, switch_min, switch_max);
        setting.float_val = animate(setting.float_val, setting.bool_val ? 1.0f : 0.0f, 14.0f);
        draw_switch(draw_list, switch_min, 28.0f, 16.0f, setting.float_val, hovered ? 1.0f : 0.0f);

        if(hovered && clicked) {
            setting.bool_val = !setting.bool_val;
        }

        return;
    }

    if(setting.type == SettingType::Mode) {
        if(setting.modes.empty()) {
            return;
        }

        bool is_open = open_dropdown == &setting;
        const char* current = setting.modes[setting.mode_index].c_str();
        float widest = 0.0f;

        for(const std::string& mode : setting.modes) {
            widest = std::max(widest, text_size(font_small, mode.c_str()).x);
        }

        const float button_height = 22.0f;
        ImVec2 button_min(right_x - std::max(widest + 36.0f, 110.0f), y + 5.0f);
        ImVec2 button_max(right_x, button_min.y + button_height);
        bool hovered = inside(mouse, button_min, button_max);
        ImU32 background = hovered || is_open ? theme::panel_hover : theme::raised;
        ImU32 border = is_open ? theme::accent : (hovered ? theme::border_hi : theme::border);
        ImU32 chevron_color = is_open ? theme::accent_text : theme::muted;
        ImVec2 chevron(right_x - 12.0f, button_min.y + button_height * 0.5f);
        float tip = is_open ? chevron.y - 2.0f : chevron.y + 1.5f;
        float ends = is_open ? chevron.y + 1.5f : chevron.y - 2.0f;

        box(draw_list, button_min, button_max, background, border, 6.0f);
        put_text(draw_list, font_small, ImVec2(button_min.x + 10.0f, button_min.y + (button_height - text_size(font_small, current).y) * 0.5f), theme::text, current);
        draw_list->AddLine(ImVec2(chevron.x - 3.5f, ends), ImVec2(chevron.x, tip), chevron_color, 1.5f);
        draw_list->AddLine(ImVec2(chevron.x, tip), ImVec2(chevron.x + 3.5f, ends), chevron_color, 1.5f);

        if(hovered && clicked) {
            open_dropdown = is_open ? nullptr : &setting;
        }

        if(is_open) {
            draw_mode_dropdown(setting, button_min, button_max);
        }

        return;
    }

    bool is_range = setting.type == SettingType::Range;
    int decimals = setting.step >= 1.0f ? 0 : setting.step >= 0.1f ? 1 : setting.step >= 0.01f ? 2 : 3;

    char value_text[24];
    std::snprintf(value_text, sizeof(value_text), "%.*f", decimals, setting.float_val);
    std::string label = value_text;

    if(is_range && setting.high_val > setting.float_val) {
        std::snprintf(value_text, sizeof(value_text), "%.*f", decimals, setting.high_val);
        label += std::string(" - ") + value_text;
    }

    label += setting.suffix;
    float chip_width = std::max(text_size(font_small, label.c_str()).x + 16.0f, 48.0f);
    ImVec2 chip_min(right_x - chip_width, y + 6.0f);
    ImVec2 chip_max(right_x, y + 26.0f);
    button(draw_list, font_small, chip_min, chip_max, 6.0f, {theme::raised, theme::border, theme::text}, label.c_str());

    float track_x = chip_min.x - 16.0f - kSliderWidth;
    float track_y = y + 14.0f;
    float low_x = track_x + kSliderWidth * (is_range ? slider_progress(setting, setting.float_val) : 0.0f);
    float high_x = track_x + kSliderWidth * slider_progress(setting, is_range ? setting.high_val : setting.float_val);
    draw_list->AddRectFilled(ImVec2(track_x, track_y), ImVec2(track_x + kSliderWidth, track_y + kSliderHeight), theme::track, 2.0f);

    if(high_x - low_x > kSliderWidth * 0.001f) {
        draw_list->AddRectFilled(ImVec2(low_x, track_y), ImVec2(high_x, track_y + kSliderHeight), theme::accent, 2.0f);
    }

    bool dragging = active_slider == &setting;
    bool hovered = inside(mouse, ImVec2(track_x - 8.0f, track_y - 10.0f), ImVec2(track_x + kSliderWidth + 8.0f, track_y + kSliderHeight + 10.0f));
    int lit_knob = dragging ? active_knob : nearer_knob(mouse.x, low_x, high_x);
    lit_knob = is_range ? lit_knob : 1;
    float knob_y = track_y + kSliderHeight * 0.5f;

    if(is_range) {
        draw_knob(draw_list, ImVec2(low_x, knob_y), (dragging || hovered) && lit_knob == 0, dragging);
    }

    draw_knob(draw_list, ImVec2(high_x, knob_y), (dragging || hovered) && lit_knob == 1, dragging);

    bool mouse_held = Input::instance().raw_mouse_down(0);

    if(!mouse_held) {
        active_slider = nullptr;
    }

    if(mouse_held && clicked && hovered) {
        active_slider = &setting;
        active_knob = is_range ? nearer_knob(mouse.x, low_x, high_x) : 1;
    }

    bool moving = mouse_held && active_slider == &setting;
    float progress = std::clamp((mouse.x - track_x) / kSliderWidth, 0.0f, 1.0f);
    float value = setting.min_val + progress * (setting.max_val - setting.min_val);

    if(setting.step > 0.0f) {
        value = std::round(value / setting.step) * setting.step;
    }

    if(moving && is_range && active_knob == 0) {
        setting.float_val = std::min(value, setting.high_val);
    }

    if(moving && is_range && active_knob == 1) {
        setting.high_val = std::max(value, setting.float_val);
    }

    if(moving && !is_range) {
        setting.float_val = value;
    }
}

void Gui::draw_mode_dropdown(Setting& setting, ImVec2 button_min, ImVec2 button_max) {
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    ImVec2 mouse = mouse_pos();
    ImVec2 list_min(button_min.x, button_max.y + 4.0f);
    ImVec2 list_max(button_max.x, list_min.y + setting.modes.size() * kDropdownItemHeight + 8.0f);

    draw_shadow(draw_list, list_min, list_max, 6.0f, 10.0f, 0.40f);
    box(draw_list, list_min, list_max, theme::raised, theme::border_hi, 6.0f);

    float item_y = list_min.y + 4.0f;

    for(int i = 0; i < static_cast<int>(setting.modes.size()); i++) {
        const char* label = setting.modes[i].c_str();
        ImVec2 item_min(list_min.x + 4.0f, item_y);
        ImVec2 item_max(list_max.x - 4.0f, item_y + kDropdownItemHeight);
        bool hovered = inside(mouse, item_min, item_max);
        bool picked = i == setting.mode_index;

        if(hovered || picked) {
            draw_list->AddRectFilled(item_min, item_max, picked ? theme::accent_soft : IM_COL32(255, 255, 255, 10), 4.0f);
        }

        ImU32 text_color = picked ? theme::accent_text : (hovered ? theme::text : theme::soft);
        float text_y = item_y + (kDropdownItemHeight - text_size(font_small, label).y) * 0.5f;
        put_text(draw_list, font_small, ImVec2(list_min.x + 10.0f, text_y), text_color, label);

        if(hovered && clicked) {
            setting.mode_index = i;
            open_dropdown = nullptr;
        }

        item_y += kDropdownItemHeight;
    }

    if(clicked && !inside(mouse, button_min, list_max)) {
        open_dropdown = nullptr;
    }
}
}
