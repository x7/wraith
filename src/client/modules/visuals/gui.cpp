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

    if(name == "Profiles") {
        draw_list->AddRect(offset(center, -6.0f, -6.0f), offset(center, 6.0f, 6.0f), color, 2.5f, 0, 1.4f);
        draw_list->AddLine(offset(center, -3.0f, -1.5f), offset(center, 3.0f, -1.5f), color, 1.4f);
        draw_list->AddLine(offset(center, -3.0f, 2.0f), offset(center, 1.0f, 2.0f), color, 1.4f);

        return;
    }

    draw_list->AddCircleFilled(center, 3.0f, color);
}

namespace {
constexpr ImU32 kBackground = IM_COL32(20, 21, 27, 255);
constexpr ImU32 kSidebar = IM_COL32(15, 16, 21, 255);
constexpr ImU32 kCard = IM_COL32(27, 28, 36, 255);
constexpr ImU32 kCardHover = IM_COL32(32, 34, 43, 255);
constexpr ImU32 kSunken = IM_COL32(17, 18, 23, 255);
constexpr ImU32 kControl = IM_COL32(255, 255, 255, 24);
constexpr ImU32 kControlHover = IM_COL32(255, 255, 255, 40);
constexpr ImU32 kLine = IM_COL32(255, 255, 255, 18);
constexpr ImU32 kAccentHover = IM_COL32(118, 121, 248, 255);
constexpr ImU32 kRed = IM_COL32(248, 113, 113, 255);
constexpr ImU32 kWhite = IM_COL32(255, 255, 255, 255);
constexpr ImU32 kClear = IM_COL32(0, 0, 0, 0);

constexpr float kWindowWidth = 940.0f;
constexpr float kWindowHeight = 560.0f;
constexpr float kSidebarWidth = 184.0f;
constexpr float kHeaderHeight = 72.0f;
constexpr float kPadding = 20.0f;
constexpr float kGap = 10.0f;
constexpr float kSideItemHeight = 38.0f;
constexpr float kCardHeight = 58.0f;
constexpr float kCardPadding = 16.0f;
constexpr float kRowHeight = 34.0f;
constexpr float kSliderRowHeight = 46.0f;
constexpr float kModeHeight = 28.0f;
constexpr float kProfileHeight = 60.0f;
constexpr float kProfileActions = 288.0f;
constexpr float kWindowRound = 14.0f;
constexpr float kCardRound = 11.0f;
constexpr float kRound = 8.0f;
constexpr float kScrollStep = 70.0f;

enum class ButtonLook {
    Plain,
    Accent,
    Waiting,
    Danger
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

bool inside(ImVec2 point, ImVec2 min, ImVec2 max) {
    return point.x >= min.x && point.x < max.x && point.y >= min.y && point.y < max.y;
}

bool hovering(ImVec2 min, ImVec2 max) {
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    ImVec2 mouse = ImGui::GetIO().MousePos;

    return inside(mouse, min, max) && inside(mouse, draw_list->GetClipRectMin(), draw_list->GetClipRectMax());
}

void put_middle(ImFont* font, float x, float middle, ImU32 color, const char* text) {
    put_text(ImGui::GetWindowDrawList(), font, ImVec2(x, middle - font->FontSize * 0.5f), color, text);
}

void put_centered(ImFont* font, ImVec2 min, ImVec2 max, ImU32 color, const char* text) {
    put_middle(font, min.x + (max.x - min.x - text_size(font, text).x) * 0.5f, (min.y + max.y) * 0.5f, color, text);
}

bool button(ImFont* font, ImVec2 min, ImVec2 max, ButtonLook look, const char* label) {
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    bool hovered = hovering(min, max);
    ImU32 fill = hovered ? kControlHover : kControl;
    ImU32 text = hovered ? theme::text : theme::soft;

    if(look == ButtonLook::Accent) {
        fill = hovered ? kAccentHover : theme::accent;
        text = kWhite;
    }

    if(look == ButtonLook::Waiting) {
        fill = with_alpha(theme::accent, 0.22f);
        text = theme::accent_text;
    }

    if(look == ButtonLook::Danger && hovered) {
        fill = with_alpha(kRed, 0.16f);
        text = kRed;
    }

    draw_list->AddRectFilled(min, max, fill, kRound);
    put_centered(font, min, max, text, label);

    return hovered;
}

bool switch_row(ImFont* font, ImVec2 pos, float width, const char* label, float progress) {
    bool hovered = hovering(pos, ImVec2(pos.x + width, pos.y + kRowHeight));
    put_middle(font, pos.x, pos.y + kRowHeight * 0.5f, hovered ? theme::text : theme::soft, label);
    draw_switch(ImGui::GetWindowDrawList(), ImVec2(pos.x + width - 36.0f, pos.y + 7.0f), progress, hovered ? 1.0f : 0.0f, 1.0f);

    return hovered;
}

void draw_knob(ImVec2 center, bool lit) {
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    draw_list->AddCircleFilled(center, lit ? 11.0f : 0.0f, with_alpha(theme::accent, 0.25f));
    draw_list->AddCircleFilled(center, 7.0f, kWhite);
}

void draw_chevron(ImVec2 center, float turn, ImU32 color) {
    float reach = 2.2f - 4.4f * turn;
    ImVec2 points[3] = {offset(center, -4.5f, -reach), offset(center, 0.0f, reach), offset(center, 4.5f, -reach)};
    ImGui::GetWindowDrawList()->AddPolyline(points, 3, color, 0, 1.7f);
}

void input_box(ImFont* font, const char* id, const char* hint, char* buffer, size_t size, ImVec2 min, ImVec2 max, float indent) {
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    float padding_y = (max.y - min.y - font->FontSize) * 0.5f;
    draw_list->AddRectFilled(min, max, kSunken, kRound);
    ImGui::PushFont(font);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f, padding_y));
    ImGui::SetCursorScreenPos(ImVec2(min.x + indent, min.y));
    ImGui::SetNextItemWidth(max.x - min.x - indent - 8.0f);
    ImGui::InputTextWithHint(id, hint, buffer, size);
    draw_list->AddRect(min, max, ImGui::IsItemActive() ? theme::accent : (hovering(min, max) ? kControlHover : kLine), kRound);
    ImGui::PopStyleVar();
    ImGui::PopFont();
}

std::string lowercase(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), ::tolower);

    return text;
}

int modes_per_line(ImFont* font, const Setting& setting, float width) {
    int count = static_cast<int>(setting.modes.size());
    int lines = 1;
    int per_line = count;
    float widest = 0.0f;

    for(const std::string& mode : setting.modes) {
        widest = std::max(widest, text_size(font, mode.c_str()).x + 6.0f);
    }

    while(per_line > 1 && widest > width / per_line) {
        lines++;
        per_line = (count + lines - 1) / lines;
    }

    return per_line;
}

float setting_height(ImFont* font, const Setting& setting, float width) {
    if(setting.type == SettingType::Toggle) {
        return kRowHeight;
    }

    if(setting.type != SettingType::Mode || setting.modes.empty()) {
        return kSliderRowHeight;
    }

    int per_line = modes_per_line(font, setting, width);
    int lines = (static_cast<int>(setting.modes.size()) + per_line - 1) / per_line;

    return 28.0f + lines * kModeHeight + 8.0f;
}

void fade_vertices(ImDrawList* draw_list, float alpha) {
    for(ImDrawVert& vertex : draw_list->VtxBuffer) {
        vertex.col = with_alpha(vertex.col, alpha);
    }
}

std::string bind_label(bool binding, int keybind) {
    if(binding) {
        return "Press a key";
    }

    if(keybind == 0) {
        return "Set Key";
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

float gui_setting(const char* name, float fallback) {
    Module* module = ModuleManager::instance().find("GUI");
    Setting* setting = module ? module->setting(name) : nullptr;

    return setting ? setting->float_val : fallback;
}

struct Zoom {
    ImVec2 center;
    float open;
    float scale;
    float alpha;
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
    fade_vertices(window->DrawList, zoom.alpha);

    for(ImDrawCmd& cmd : window->DrawList->CmdBuffer) {
        scale_rect(cmd.ClipRect, zoom.center, zoom.open);
        scale_rect(cmd.ClipRect, ImVec2(0.0f, 0.0f), zoom.scale);
    }
}

void zoom_gui(const Zoom& zoom) {
    ImGuiWindow* root = ImGui::FindWindowByName("##wraith_main");

    if((zoom.open == 1.0f && zoom.scale == 1.0f && zoom.alpha == 1.0f) || !root) {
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

float wanted_scale() {
    ImVec2 display = ImGui::GetIO().DisplaySize;
    float wanted = gui_setting("Scale", 100.0f) / 100.0f;

    if(display.x <= 0.0f || display.y <= 0.0f) {
        return wanted;
    }

    return std::min({wanted, display.x / kWindowWidth, display.y / kWindowHeight});
}
}

void draw_switch(ImDrawList* draw_list, ImVec2 pos, float progress, float hover, float alpha) {
    const float width = 36.0f;
    const float height = 20.0f;
    ImVec2 knob(pos.x + 10.0f + (width - height) * progress, pos.y + 10.0f);
    ImU32 track = mix(mix(kControl, kControlHover, hover), theme::accent, progress);
    draw_list->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + height), with_alpha(track, alpha), 10.0f);
    draw_list->AddCircleFilled(knob, 7.0f, with_alpha(mix(theme::muted, kWhite, progress), alpha));
}

void draw_card_frame(ImDrawList* draw_list, ImVec2 min, ImVec2 max, float hover, float lit, float alpha) {
    ImU32 fill = mix(mix(kCard, kCardHover, hover), theme::accent, lit * 0.10f);
    ImU32 border = mix(mix(kLine, kControlHover, hover), with_alpha(theme::accent, 0.6f), lit);
    draw_list->AddRectFilled(min, max, with_alpha(fill, alpha), kCardRound);
    draw_list->AddRect(min, max, with_alpha(border, alpha), kCardRound);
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
    style.FrameRounding = kRound;
    style.ScrollbarRounding = 2.0f;
    style.WindowBorderSize = 0.0f;
    style.ChildBorderSize = 0.0f;
    style.WindowPadding = ImVec2(0, 0);
    style.ItemSpacing = ImVec2(0, 0);
    style.ScrollbarSize = 5.0f;
    style.CircleTessellationMaxError = 0.15f;

    ImVec4* colors = style.Colors;
    colors[ImGuiCol_WindowBg] = to_vec(kClear);
    colors[ImGuiCol_ChildBg] = to_vec(kClear);
    colors[ImGuiCol_FrameBg] = to_vec(kClear);
    colors[ImGuiCol_Text] = to_vec(theme::text);
    colors[ImGuiCol_TextDisabled] = to_vec(theme::muted);
    colors[ImGuiCol_TextSelectedBg] = to_vec(with_alpha(theme::accent, 0.4f));
    colors[ImGuiCol_ScrollbarBg] = to_vec(kClear);
    colors[ImGuiCol_ScrollbarGrab] = to_vec(kControl);
    colors[ImGuiCol_ScrollbarGrabHovered] = to_vec(kControlHover);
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

    if(ImGui::GetCurrentContext()) {
        ui_scale = wanted_scale();
    }
}

void Gui::smooth_scroll(float& target) {
    float wheel = ImGui::IsWindowHovered() ? ImGui::GetIO().MouseWheel : 0.0f;
    bool dragging = ImGui::GetActiveID() == ImGui::GetWindowScrollbarID(ImGui::GetCurrentWindow(), ImGuiAxis_Y);
    target = dragging ? ImGui::GetScrollY() : target - wheel * kScrollStep;
    target = std::clamp(target, 0.0f, ImGui::GetScrollMaxY());
    ImGui::SetScrollY(animate(ImGui::GetScrollY(), target, 18.0f));
}

void Gui::update_scale() {
    float wanted = wanted_scale();

    if(active_slider || wanted == ui_scale) {
        return;
    }

    ImVec2 half(kWindowWidth * 0.5f, kWindowHeight * 0.5f);
    ImVec2 center((window_pos.x + half.x) * ui_scale, (window_pos.y + half.y) * ui_scale);
    window_pos = ImVec2(center.x / wanted - half.x, center.y / wanted - half.y);
    ui_scale = wanted;
}

void Gui::update_binding() {
    int pressed_key = is_binding() ? Input::instance().last_key_pressed() : 0;
    int new_bind = pressed_key == XK_Escape || pressed_key == XK_BackSpace ? 0 : pressed_key;

    if(pressed_key == 0) {
        return;
    }

    if(binding_module) {
        binding_module->keybind = new_bind;
        binding_module = nullptr;

        return;
    }

    ConfigManager::instance().set_profile_bind(binding_profile, new_bind);
    binding_profile.clear();
}

void Gui::render() {
    for(Module& module : ModuleManager::instance().all()) {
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
        open_scale = 0.96f;
        clicked = false;

        return;
    }

    clicked = input.raw_mouse_clicked(0);
    right_clicked = input.raw_mouse_clicked(1);
    active_slider = input.raw_mouse_down(0) ? active_slider : nullptr;
    dragging_window = dragging_window && input.raw_mouse_down(0);
    open_alpha = animate(open_alpha, 1.0f, 18.0f);
    open_scale = animate(open_scale, 1.0f, 16.0f);
    page_anim = animate(page_anim, 1.0f, 14.0f);
    update_binding();
    update_scale();

    if(dragging_window) {
        window_pos = ImVec2(io.MousePos.x - drag_offset.x, io.MousePos.y - drag_offset.y);
    }

    ImVec2 room(io.DisplaySize.x / ui_scale - kWindowWidth, io.DisplaySize.y / ui_scale - kWindowHeight);
    window_pos = window_placed ? window_pos : ImVec2(room.x * 0.5f, room.y * 0.5f);
    window_pos.x = std::clamp(window_pos.x, 0.0f, std::max(0.0f, room.x));
    window_pos.y = std::clamp(window_pos.y, 0.0f, std::max(0.0f, room.y));
    window_placed = true;

    ImVec2 pos = window_pos;
    ImVec2 max(pos.x + kWindowWidth, pos.y + kWindowHeight);
    Zoom zoom = {ImVec2((pos.x + max.x) * 0.5f, (pos.y + max.y) * 0.5f), open_scale, ui_scale, open_alpha};
    float dim = gui_setting("Background Dim", 45.0f) / 100.0f;
    ImDrawList* backdrop = ImGui::GetBackgroundDrawList();
    backdrop->AddRectFilled(ImVec2(0, 0), io.DisplaySize, with_alpha(IM_COL32(0, 0, 0, 255), dim * open_alpha));
    int shadow_start = backdrop->VtxBuffer.Size;
    draw_shadow(backdrop, pos, max, kWindowRound, 30.0f, 0.5f * open_alpha);
    zoom_list(backdrop, shadow_start, zoom);

    ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImVec2 viewport_size = viewport->Size;
    viewport->Size = ImVec2(io.DisplaySize.x / ui_scale, io.DisplaySize.y / ui_scale);
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(ImVec2(kWindowWidth, kWindowHeight));
    ImGui::Begin("##wraith_main", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove);

    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    float page_x = pos.x + kSidebarWidth;
    draw_list->AddRectFilled(pos, max, kBackground, kWindowRound);
    draw_list->AddRectFilled(pos, ImVec2(page_x, max.y), kSidebar, kWindowRound, ImDrawFlags_RoundCornersLeft);
    draw_sidebar(pos, max.y);
    draw_header(ImVec2(page_x + kPadding, pos.y), max.x - kPadding);

    float width = kWindowWidth - kSidebarWidth - kPadding * 2.0f;
    ImGui::SetCursorScreenPos(ImVec2(page_x + kPadding, pos.y + kHeaderHeight - 4.0f));
    ImGui::BeginChild("##page", ImVec2(width + 13.0f, kWindowHeight - kHeaderHeight + 2.0f), false, ImGuiWindowFlags_NoScrollWithMouse);
    smooth_scroll(page_scroll);
    ImVec2 start = ImGui::GetCursorScreenPos();
    ImVec2 content(start.x, start.y + 4.0f + (1.0f - page_anim) * 10.0f);
    float bottom = profiles_open ? draw_profiles(content, width) : draw_modules(content, width);
    ImGui::SetCursorScreenPos(start);
    ImGui::Dummy(ImVec2(width, bottom - content.y + kPadding + 2.0f));
    fade_vertices(ImGui::GetWindowDrawList(), page_anim);
    ImGui::EndChild();
    draw_list->AddRect(pos, max, kLine, kWindowRound);
    ImGui::End();
    viewport->Size = viewport_size;
    zoom_gui(zoom);

    if(soft_cursor) {
        ImVec2 real(io.MousePos.x * ui_scale, io.MousePos.y * ui_scale);
        ImGui::RenderMouseCursor(real, 1.0f, ImGui::GetMouseCursor(), IM_COL32_WHITE, IM_COL32_BLACK, IM_COL32(0, 0, 0, 48));
    }
}

void Gui::open_page(int category, bool profiles) {
    if(category == selected_category && profiles == profiles_open && search_text[0] == '\0') {
        return;
    }

    selected_category = category;
    profiles_open = profiles;
    page_scroll = 0.0f;
    page_anim = 0.0f;
    binding_module = nullptr;
    binding_profile.clear();
    std::memset(search_text, 0, sizeof(search_text));
}

void Gui::draw_sidebar(ImVec2 pos, float bottom) {
    ModuleManager& manager = ModuleManager::instance();
    std::vector<std::string> categories = manager.categories();
    int profiles_slot = static_cast<int>(categories.size());
    float item_x = pos.x + 12.0f;
    float item_width = kSidebarWidth - 24.0f;
    float step = kSideItemHeight + 4.0f;
    float list_y = pos.y + kHeaderHeight;
    float slot = static_cast<float>(profiles_open ? profiles_slot : selected_category);
    highlight = highlight < 0.0f ? slot : animate(highlight, slot, 18.0f);
    ImVec2 lit_min(item_x, list_y + highlight * step);
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    draw_list->AddRectFilled(lit_min, ImVec2(item_x + item_width, lit_min.y + kSideItemHeight), with_alpha(theme::accent, 0.16f), kRound);
    put_middle(font_title, item_x + 12.0f, pos.y + kHeaderHeight * 0.5f, theme::text, "Wraith");

    for(int i = 0; i < profiles_slot; i++) {
        std::vector<Module*> modules = manager.modules_in(categories[i]);
        int enabled = static_cast<int>(std::count_if(modules.begin(), modules.end(), [](const Module* module) {
            return module->enabled;
        }));
        std::string count = enabled > 0 ? std::to_string(enabled) : "";

        if(draw_side_item(categories[i], ImVec2(item_x, list_y + i * step), item_width, !profiles_open && selected_category == i, count)) {
            open_page(i, false);
        }
    }

    if(draw_side_item("Profiles", ImVec2(item_x, list_y + profiles_slot * step), item_width, profiles_open, "")) {
        open_page(selected_category, true);
    }

    ImVec2 unload_min(item_x, bottom - 12.0f - kSideItemHeight);
    ImVec2 unload_max(item_x + item_width, bottom - 12.0f);
    bool hovered = hovering(unload_min, unload_max);
    ImU32 color = hovered ? kRed : theme::muted;
    ImVec2 icon(unload_min.x + 20.0f, unload_min.y + kSideItemHeight * 0.5f);
    draw_list->AddRectFilled(unload_min, unload_max, hovered ? with_alpha(kRed, 0.12f) : kClear, kRound);
    draw_list->PathArcTo(icon, 6.0f, -IM_PI * 0.28f, IM_PI * 1.28f, 20);
    draw_list->PathStroke(color, 0, 1.6f);
    draw_list->AddLine(offset(icon, 0.0f, -7.5f), offset(icon, 0.0f, -1.0f), color, 1.6f);
    put_middle(font_main, unload_min.x + 40.0f, icon.y, color, "Unload");
    unload_requested = unload_requested || (hovered && clicked);
}

bool Gui::draw_side_item(const std::string& label, ImVec2 pos, float width, bool active, const std::string& count) {
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    ImVec2 max(pos.x + width, pos.y + kSideItemHeight);
    float middle = (pos.y + max.y) * 0.5f;
    bool hovered = hovering(pos, max);
    ImU32 color = active || hovered ? theme::text : theme::muted;

    if(hovered && !active) {
        draw_list->AddRectFilled(pos, max, with_alpha(kWhite, 0.04f), kRound);
    }

    draw_category_icon(draw_list, label, ImVec2(pos.x + 20.0f, middle), active ? theme::accent_text : color);
    put_middle(active ? font_bold : font_main, pos.x + 40.0f, middle, color, label.c_str());
    put_middle(font_small, max.x - 12.0f - text_size(font_small, count.c_str()).x, middle, active ? theme::accent_text : theme::muted, count.c_str());

    return hovered && clicked;
}

void Gui::draw_header(ImVec2 pos, float right) {
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    ImVec2 mouse = ImGui::GetIO().MousePos;
    float middle = pos.y + kHeaderHeight * 0.5f;
    std::vector<std::string> categories = ModuleManager::instance().categories();
    std::string title = profiles_open ? "Profiles" : (search_text[0] ? "Search" : categories[selected_category]);
    ImVec2 tool_min(right - (profiles_open ? 110.0f : 230.0f), middle - 17.0f);
    ImVec2 tool_max(right, middle + 17.0f);
    put_middle(font_title, pos.x, middle, theme::text, title.c_str());

    if(profiles_open && button(font_main, tool_min, tool_max, ButtonLook::Plain, "Open folder") && clicked) {
        ConfigManager::instance().open_profiles_folder();
    }

    if(!profiles_open) {
        ImVec2 glass(tool_min.x + 16.0f, middle - 1.0f);
        input_box(font_main, "##search", "Search modules", search_text, sizeof(search_text), tool_min, tool_max, 26.0f);
        draw_list->AddCircle(glass, 4.5f, theme::muted, 0, 1.6f);
        draw_list->AddLine(offset(glass, 3.4f, 3.4f), offset(glass, 6.6f, 6.6f), theme::muted, 1.6f);
    }

    if(clicked && inside(mouse, window_pos, ImVec2(window_pos.x + kWindowWidth, pos.y + kHeaderHeight)) && !inside(mouse, tool_min, tool_max)) {
        dragging_window = true;
        drag_offset = ImVec2(mouse.x - window_pos.x, mouse.y - window_pos.y);
    }
}

float Gui::draw_modules(ImVec2 pos, float width) {
    ModuleManager& manager = ModuleManager::instance();
    std::string search = lowercase(search_text);
    std::string category = manager.categories()[selected_category];
    std::vector<Module*> listed;

    for(Module& module : manager.all()) {
        bool matches = search.empty() ? module.category == category : lowercase(module.name).find(search) != std::string::npos;

        if(matches) {
            listed.push_back(&module);
        }
    }

    std::sort(listed.begin(), listed.end(), [](const Module* first, const Module* second) {
        return first->name < second->name;
    });

    float card_width = (width - kGap) * 0.5f;
    float bottoms[2] = {pos.y, pos.y};

    for(size_t i = 0; i < listed.size(); i++) {
        float& bottom = bottoms[i % 2];
        bottom += draw_card(*listed[i], ImVec2(pos.x + (i % 2) * (card_width + kGap), bottom), card_width) + kGap;
    }

    if(listed.empty()) {
        put_centered(font_main, pos, ImVec2(pos.x + width, pos.y + 120.0f), theme::muted, "Nothing matches your search");
    }

    return std::max(bottoms[0], bottoms[1]) - kGap;
}

float Gui::draw_card(Module& module, ImVec2 pos, float width) {
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    float inner = width - kCardPadding * 2.0f;
    ImVec2 arrow_min(pos.x + width - (module.bind_only ? 44.0f : 88.0f), pos.y);
    float text_x = pos.x + kCardPadding;
    float text_width = arrow_min.x - text_x - 2.0f;
    const char* full_description = module.description.c_str();
    float extra_lines = font_small->CalcTextSizeA(font_small->FontSize, FLT_MAX, text_width, full_description).y - font_small->FontSize;
    float body = kRowHeight + (module.keybind ? kRowHeight : 0.0f) + 14.0f;

    for(const Setting& setting : module.settings) {
        body += setting_visible(&module, setting) ? setting_height(font_small, setting, inner) : 0.0f;
    }

    module.settings_anim = animate(module.settings_anim, module.settings_open ? 1.0f : 0.0f, 18.0f);
    float head = kCardHeight + std::max(0.0f, extra_lines) * module.settings_anim;
    float height = head + body * module.settings_anim;
    ImVec2 max(pos.x + width, pos.y + height);
    ImVec2 head_max(max.x, pos.y + head);
    ImVec2 arrow_max(arrow_min.x + 32.0f, head_max.y);
    bool hovered = hovering(pos, head_max);
    bool on_arrow = hovering(arrow_min, arrow_max);
    bool can_toggle = !module.bind_only && !module.held_by_bind();
    bool toggles = hovered && clicked && !on_arrow && can_toggle;
    bool opens = hovered && (right_clicked || (clicked && !toggles));

    if(toggles) {
        module.enabled = !module.enabled;
    }

    if(opens) {
        module.settings_open = !module.settings_open;
    }

    module.hover_anim = animate(module.hover_anim, hovered ? 1.0f : 0.0f, 16.0f);
    module.toggle_anim = animate(module.toggle_anim, module.enabled ? 1.0f : 0.0f, 16.0f);
    draw_card_frame(draw_list, pos, max, module.hover_anim, module.toggle_anim, 1.0f);

    std::string key = module.keybind ? bind_label(false, module.keybind) : "";
    float key_width = key.empty() ? 0.0f : text_size(font_small, key.c_str()).x + 12.0f;
    std::string name = fit_text(font_bold, module.name, text_width - key_width - 8.0f);
    std::string description = module.settings_open ? module.description : fit_text(font_small, module.description, text_width);
    put_text(draw_list, font_bold, ImVec2(text_x, pos.y + 11.0f), mix(theme::soft, kWhite, module.toggle_anim), name.c_str());
    draw_list->AddText(font_small, font_small->FontSize, ImVec2(text_x, pos.y + 32.0f), theme::muted, description.c_str(), nullptr, module.settings_open ? text_width : 0.0f);
    draw_chevron(ImVec2(arrow_min.x + 16.0f, pos.y + kCardHeight * 0.5f), module.settings_anim, on_arrow || module.settings_open ? theme::text : theme::dim);

    if(key_width > 0.0f) {
        ImVec2 key_min(std::round(text_x + text_size(font_bold, name.c_str()).x + 8.0f), pos.y + 10.0f);
        ImVec2 key_max(key_min.x + key_width, key_min.y + 18.0f);
        draw_list->AddRectFilled(key_min, key_max, with_alpha(kWhite, 0.08f), 5.0f);
        put_centered(font_small, key_min, key_max, theme::soft, key.c_str());
    }

    if(!module.bind_only) {
        draw_switch(draw_list, ImVec2(max.x - 14.0f - 36.0f, pos.y + kCardHeight * 0.5f - 10.0f), module.toggle_anim, module.hover_anim, 1.0f);
    }

    if(module.settings_anim > 0.0f) {
        draw_list->PushClipRect(ImVec2(pos.x, head_max.y), max, true);
        draw_card_body(module, ImVec2(text_x, head_max.y), inner);
        draw_list->PopClipRect();
    }

    return height;
}

void Gui::draw_card_body(Module& module, ImVec2 pos, float width) {
    float right = pos.x + width;
    float y = pos.y + 6.0f;
    bool binding = binding_module == &module;
    std::string key = bind_label(binding, module.keybind);
    float key_width = std::max(64.0f, text_size(font_small, key.c_str()).x + 24.0f);
    ImGui::GetWindowDrawList()->AddLine(ImVec2(pos.x, pos.y), ImVec2(right, pos.y), with_alpha(kWhite, 0.07f));
    put_middle(font_small, pos.x, y + kRowHeight * 0.5f, theme::soft, "Keybind");

    if(button(font_small, ImVec2(right - key_width, y + 5.0f), ImVec2(right, y + 29.0f), binding ? ButtonLook::Waiting : ButtonLook::Plain, key.c_str()) && clicked) {
        binding_module = binding ? nullptr : &module;
        binding_profile.clear();
    }

    y += kRowHeight;

    if(module.keybind && switch_row(font_small, ImVec2(pos.x, y), width, "Only while held", module.hold_bind ? 1.0f : 0.0f) && clicked) {
        module.hold_bind = !module.hold_bind;
        module.enabled = module.enabled && !module.hold_bind;
    }

    y += module.keybind ? kRowHeight : 0.0f;

    for(Setting& setting : module.settings) {
        if(setting_visible(&module, setting)) {
            draw_setting(setting, ImVec2(pos.x, y), width);
            y += setting_height(font_small, setting, width);
        }
    }
}

void Gui::draw_setting(Setting& setting, ImVec2 pos, float width) {
    if(setting.type == SettingType::Toggle) {
        setting.float_val = animate(setting.float_val, setting.bool_val ? 1.0f : 0.0f, 18.0f);

        if(switch_row(font_small, pos, width, setting.name.c_str(), setting.float_val) && clicked) {
            setting.bool_val = !setting.bool_val;
        }

        return;
    }

    put_middle(font_small, pos.x, pos.y + 15.0f, theme::soft, setting.name.c_str());

    if(setting.type == SettingType::Mode) {
        draw_modes(setting, ImVec2(pos.x, pos.y + 28.0f), width);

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
    put_middle(font_small, pos.x + width - text_size(font_small, label.c_str()).x, pos.y + 15.0f, theme::text, label.c_str());

    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    float mouse_x = ImGui::GetIO().MousePos.x;
    float track_x = pos.x + 7.0f;
    float track_width = width - 14.0f;
    float track_y = pos.y + 34.0f;
    float low_x = track_x + track_width * slider_progress(setting, setting.float_val);
    float high_x = track_x + track_width * slider_progress(setting, is_range ? setting.high_val : setting.float_val);
    bool hovered = hovering(ImVec2(pos.x, track_y - 9.0f), ImVec2(pos.x + width, track_y + 9.0f));
    int nearest = is_range ? nearer_knob(mouse_x, low_x, high_x) : 1;

    if(clicked && hovered) {
        active_slider = &setting;
        active_knob = nearest;
    }

    bool dragging = active_slider == &setting;
    int lit_knob = dragging ? active_knob : nearest;
    bool lit = dragging || (hovered && !active_slider);
    draw_list->AddRectFilled(ImVec2(pos.x, track_y - 2.0f), ImVec2(pos.x + width, track_y + 2.0f), kControl, 2.0f);
    draw_list->AddRectFilled(ImVec2(is_range ? low_x : pos.x, track_y - 2.0f), ImVec2(high_x, track_y + 2.0f), theme::accent, 2.0f);

    if(is_range) {
        draw_knob(ImVec2(low_x, track_y), lit && lit_knob == 0);
    }

    draw_knob(ImVec2(high_x, track_y), lit && lit_knob == 1);

    if(!dragging) {
        return;
    }

    float value = setting.min_val + std::clamp((mouse_x - track_x) / track_width, 0.0f, 1.0f) * (setting.max_val - setting.min_val);

    if(setting.step > 0.0f) {
        value = std::round(value / setting.step) * setting.step;
    }

    if(!is_range) {
        setting.float_val = value;

        return;
    }

    if(active_knob == 0) {
        setting.float_val = std::min(value, setting.high_val);
    }

    if(active_knob == 1) {
        setting.high_val = std::max(value, setting.float_val);
    }
}

void Gui::draw_modes(Setting& setting, ImVec2 pos, float width) {
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    int count = static_cast<int>(setting.modes.size());

    if(count == 0) {
        return;
    }

    int per_line = modes_per_line(font_small, setting, width);
    int lines = (count + per_line - 1) / per_line;
    float cell = width / per_line;
    setting.float_val = animate(setting.float_val, static_cast<float>(setting.mode_index), 20.0f);
    int from = std::clamp(static_cast<int>(setting.float_val), 0, count - 1);
    int to = std::min(from + 1, count - 1);
    float between = setting.float_val - from;
    float column = (from % per_line) + ((to % per_line) - (from % per_line)) * between;
    float line = (from / per_line) + ((to / per_line) - (from / per_line)) * between;
    ImVec2 thumb(pos.x + column * cell + 2.0f, pos.y + line * kModeHeight + 2.0f);
    draw_list->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + lines * kModeHeight), kSunken, kRound);
    draw_list->AddRectFilled(thumb, ImVec2(thumb.x + cell - 4.0f, thumb.y + kModeHeight - 4.0f), theme::accent, 6.0f);

    for(int i = 0; i < count; i++) {
        ImVec2 min(pos.x + (i % per_line) * cell, pos.y + (i / per_line) * kModeHeight);
        ImVec2 max(min.x + cell, min.y + kModeHeight);
        bool hovered = hovering(min, max);
        ImU32 color = i == setting.mode_index ? kWhite : (hovered ? theme::text : theme::muted);
        put_centered(font_small, min, max, color, setting.modes[i].c_str());

        if(hovered && clicked) {
            setting.mode_index = i;
        }
    }
}

float Gui::draw_profiles(ImVec2 pos, float width) {
    ConfigManager& config = ConfigManager::instance();
    float right = pos.x + width;
    float y = pos.y + 36.0f + kGap;
    input_box(font_main, "##profile_name", "New profile name", new_profile_name, sizeof(new_profile_name), pos, ImVec2(right - 92.0f, pos.y + 36.0f), 10.0f);

    if(button(font_bold, ImVec2(right - 82.0f, pos.y), ImVec2(right, pos.y + 36.0f), ButtonLook::Accent, "Save") && clicked && new_profile_name[0] != '\0') {
        config.save(new_profile_name);
        config.refresh_profiles();
        std::memset(new_profile_name, 0, sizeof(new_profile_name));
    }

    std::vector<std::string> profiles = config.list_profiles();

    for(const std::string& profile : profiles) {
        draw_profile(profile, ImVec2(pos.x, y), width);
        y += kProfileHeight + 10.0f;
    }

    return y - 10.0f;
}

void Gui::draw_profile(const std::string& profile, ImVec2 pos, float width) {
    ConfigManager& config = ConfigManager::instance();
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    ImVec2 max(pos.x + width, pos.y + kProfileHeight);
    bool loaded = profile == config.current();
    bool binding = binding_profile == profile;
    bool editable = profile != "default";
    bool hovered = hovering(pos, max);
    std::time_t modified = config.profile_modified(profile);
    std::tm* local = modified > 0 ? std::localtime(&modified) : nullptr;
    char saved[48] = "";

    if(local) {
        std::strftime(saved, sizeof(saved), "Saved %b %d, %H:%M", local);
    }

    std::string note = loaded ? "In use" : (editable ? saved : "Default settings");
    std::string name = fit_text(font_bold, profile, width - 340.0f);
    draw_card_frame(draw_list, pos, max, hovered ? 1.0f : 0.0f, loaded ? 1.0f : 0.0f, 1.0f);
    put_text(draw_list, font_bold, ImVec2(pos.x + kCardPadding, pos.y + 12.0f), loaded ? kWhite : theme::soft, name.c_str());
    put_text(draw_list, font_small, ImVec2(pos.x + kCardPadding, pos.y + 33.0f), loaded ? theme::accent_text : theme::muted, note.c_str());

    float left = max.x - 14.0f - kProfileActions;
    auto action = [&](float button_width, ButtonLook look, const char* label) {
        ImVec2 min(left, pos.y + 15.0f);
        ImVec2 end(left + button_width, max.y - 15.0f);
        left = end.x + 6.0f;

        return button(font_small, min, end, look, label) && clicked;
    };

    if(action(62.0f, ButtonLook::Accent, "Load")) {
        config.load(profile);
    }

    if(editable && action(62.0f, ButtonLook::Plain, "Save")) {
        config.save(profile);
    }

    if(action(84.0f, binding ? ButtonLook::Waiting : ButtonLook::Plain, bind_label(binding, config.profile_bind(profile)).c_str())) {
        binding_profile = binding ? std::string() : profile;
        binding_module = nullptr;
    }

    if(editable && action(62.0f, ButtonLook::Danger, "Delete")) {
        config.remove(profile);
        binding_profile.clear();
    }
}
}
