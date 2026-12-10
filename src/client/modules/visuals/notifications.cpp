#include "../module.h"
#include "../../gui/gui.h"

#include <algorithm>
#include <unordered_map>
#include <vector>

namespace wraith {
namespace {
void render(Module& notifications);

Module create() {
    Module module;
    module.name = "Notifications";
    module.category = "Visuals";
    module.description = "Pops up when a module turns on or off";
    module.enabled = true;
    module.render = render;

    return module;
}

RegisterModule registration(create);

constexpr float kToastLifetime = 2.5f;
constexpr float kToastEnterTime = 0.30f;
constexpr float kToastExitTime = 0.50f;
constexpr float kToastWidth = 184.0f;
constexpr float kToastHeight = 48.0f;
constexpr float kToastGap = 6.0f;
constexpr float kToastMargin = 16.0f;
constexpr size_t kMaxToasts = 5;

struct Toast {
    std::string name;
    std::string category;
    bool on;
    std::string detail;
    float age = 0.0f;
    float y = -1.0f;
    float state_anim = 0.0f;
};

std::vector<Toast> toasts;
std::unordered_map<std::string, bool> last_state;
bool greeted = false;

void push(Toast toast) {
    toast.state_anim = toast.on ? 0.0f : 1.0f;

    if(toasts.size() >= kMaxToasts) {
        toasts.erase(toasts.begin());
    }

    toasts.push_back(toast);
}

void render(Module& notifications) {
    std::vector<Toast> flipped;

    for(Module& module : ModuleManager::instance().all()) {
        auto known = last_state.find(module.name);

        if(known != last_state.end() && known->second != module.enabled) {
            flipped.push_back({module.name, module.category, module.enabled, module.enabled ? "Enabled" : "Disabled"});
        }

        last_state[module.name] = module.enabled;
    }

    bool announce = notifications.enabled && flipped.size() < 3;

    if(notifications.enabled && !greeted) {
        push({"Wraith", "", true, "Injected"});
    }

    greeted = true;

    for(size_t i = 0; announce && i < flipped.size(); i++) {
        push(flipped[i]);
    }

    float delta_time = frame_time();

    for(Toast& toast : toasts) {
        toast.age += delta_time;
    }

    toasts.erase(std::remove_if(toasts.begin(), toasts.end(), [](const Toast& toast) {
        return toast.age >= kToastLifetime;
    }), toasts.end());

    ImFont* font_bold = Gui::instance().bold_font();
    ImFont* font_small = Gui::instance().small_font();
    ImDrawList* foreground = ImGui::GetForegroundDrawList();
    float slot_y = kToastMargin;
    float previous_bottom = kToastMargin;

    for(size_t i = 0; font_bold && font_small && i < toasts.size(); i++) {
        Toast& toast = toasts[i];
        float exit = std::clamp((toast.age - (kToastLifetime - kToastExitTime)) / kToastExitTime, 0.0f, 1.0f);
        float slot = (kToastHeight + kToastGap) * (1.0f - smooth((exit - 0.55f) / 0.45f));
        toast.y = toast.y < 0.0f ? previous_bottom : toast.y;
        toast.y = animate(toast.y, slot_y, 16.0f);
        previous_bottom = toast.y + slot;
        slot_y += slot;

        bool settled = toast.age > 0.18f;
        toast.state_anim = animate(toast.state_anim, toast.on == settled ? 1.0f : 0.0f, 14.0f);

        float pull_progress = std::clamp(exit / 0.7f, 0.0f, 1.0f);
        float pull = 1.8f * pull_progress * pull_progress * pull_progress - 0.8f * pull_progress * pull_progress;
        float offscreen = kToastWidth + kToastMargin + 12.0f;
        float alpha = std::min(ease_out(toast.age / (kToastEnterTime * 0.6f)), 1.0f - smooth((exit - 0.3f) / 0.4f));
        float state = toast.state_anim;
        float remaining = std::clamp(1.0f - toast.age / (kToastLifetime - kToastExitTime), 0.0f, 1.0f);
        ImVec2 min(kToastMargin - offscreen * (1.0f - ease_out(toast.age / kToastEnterTime)) - offscreen * pull, toast.y);
        ImVec2 max(min.x + kToastWidth, min.y + kToastHeight);
        std::string name = fit_text(font_bold, toast.name, kToastWidth - 42.0f - 14.0f);

        draw_shadow(foreground, min, max, 8.0f, 8.0f, 0.35f * alpha);
        foreground->AddRectFilled(min, max, with_alpha(IM_COL32(15, 16, 20, 238), alpha), 8.0f);
        foreground->AddRect(min, max, with_alpha(IM_COL32(255, 255, 255, 14), alpha), 8.0f, 0, 1.0f);
        draw_category_icon(foreground, toast.category, ImVec2(min.x + 22.0f, min.y + kToastHeight * 0.5f), with_alpha(mix(theme::dim, theme::accent_text, state), alpha));
        put_text(foreground, font_bold, ImVec2(min.x + 42.0f, min.y + 8.0f), with_alpha(theme::text, alpha), name.c_str());
        put_text(foreground, font_small, ImVec2(min.x + 42.0f, min.y + 27.0f), with_alpha(mix(theme::muted, theme::accent_text, state), alpha), toast.detail.c_str());
        foreground->AddRectFilled(ImVec2(min.x + 8.0f, max.y - 2.0f), ImVec2(min.x + 8.0f + (kToastWidth - 16.0f) * remaining, max.y - 0.5f), with_alpha(mix(theme::dim, theme::accent, state), alpha));
    }
}
}
}
