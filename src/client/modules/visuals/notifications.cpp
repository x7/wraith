#include "../module.h"
#include "../../gui/gui.h"

#include <algorithm>
#include <cmath>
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

constexpr float kToastLifetime = 2.4f;
constexpr float kToastEnterTime = 0.32f;
constexpr float kToastExitTime = 0.40f;
constexpr float kToastFlipDelay = 0.22f;
constexpr float kToastWidth = 212.0f;
constexpr float kToastHeight = 54.0f;
constexpr float kToastGap = 8.0f;
constexpr float kToastMargin = 16.0f;
constexpr float kTextLeft = 18.0f;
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
    auto shown = std::find_if(toasts.begin(), toasts.end(), [&](const Toast& other) {
        return other.name == toast.name && other.age < kToastLifetime - kToastExitTime;
    });

    if(shown != toasts.end()) {
        shown->on = toast.on;
        shown->detail = toast.detail;
        shown->age = std::min(shown->age, kToastEnterTime);

        return;
    }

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

        bool flipped_over = toast.age > kToastFlipDelay;
        toast.state_anim = animate(toast.state_anim, toast.on == flipped_over ? 1.0f : 0.0f, 16.0f);

        float state = toast.state_anim;
        float enter = ease_out(toast.age / kToastEnterTime);
        float alpha = enter * (1.0f - smooth(exit / 0.7f));
        float hidden = (1.0f - enter + exit * exit) * (kToastWidth + kToastMargin);
        ImVec2 min(std::round(kToastMargin - hidden), std::round(toast.y));
        ImVec2 max(min.x + kToastWidth, min.y + kToastHeight);
        ImU32 accent = with_alpha(mix(theme::muted, theme::accent_text, state), alpha);
        bool is_module = !toast.category.empty();
        float name_width = kToastWidth - kTextLeft - (is_module ? 60.0f : 14.0f);
        std::string name = fit_text(font_bold, toast.name, name_width);

        draw_shadow(foreground, min, max, 11.0f, 10.0f, 0.30f * alpha);
        draw_card_frame(foreground, min, max, 0.0f, state, alpha);
        put_text(foreground, font_bold, ImVec2(min.x + kTextLeft, min.y + 10.0f), with_alpha(mix(theme::soft, theme::text, state), alpha), name.c_str());
        put_text(foreground, font_small, ImVec2(min.x + kTextLeft, min.y + 30.0f), accent, toast.detail.c_str());

        if(is_module) {
            draw_switch(foreground, ImVec2(max.x - 50.0f, min.y + kToastHeight * 0.5f - 10.0f), state, 0.0f, alpha);
        }
    }
}
}
}
