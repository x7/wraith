#pragma once

#include "../platform/platform.h"

#include <atomic>
#include <memory>
#include <chrono>
#include <string>
#include <unordered_map>
#include <vector>

#include <imgui.h>

#if !defined(__APPLE__) && !defined(_WIN32)
#include <X11/Xlib.h>
#endif

#ifdef Success
#undef Success
#endif

namespace wraith {
class InjectorGui {
public:
    ~InjectorGui();

    bool init();
    void run(const std::string& library);

private:
    using Clock = std::chrono::steady_clock;

    enum class State {
        SelectProcess,
        Injecting,
        Injected,
        Failed
    };

#if defined(__APPLE__) || defined(_WIN32)
    void* native_pool = nullptr;
    void* native_window = nullptr;
    void* native_context = nullptr;
    bool init_window();
    void shutdown_window();
#else
    Display* display = nullptr;
    Window window = 0;
    void* glx_context = nullptr;
#endif
    int width = 480;
    int height = 400;

    bool dragging = false;
    int drag_start_x = 0;
    int drag_start_y = 0;
    int window_start_x = 0;
    int window_start_y = 0;

    State state = State::SelectProcess;
    std::vector<platform::McProcess> processes;
    int selected = -1;
    std::string library_path;
    Clock::time_point success_time;
    Clock::time_point inject_start_time;
    Clock::time_point last_rescan;
    struct InjectionResult {
        std::string error;
        std::atomic<bool> done{false};
        std::atomic<bool> success{false};
    };
    std::shared_ptr<InjectionResult> injection = std::make_shared<InjectionResult>();

    ImFont* font_title = nullptr;
    ImFont* font_bold = nullptr;
    ImFont* font_main = nullptr;
    ImFont* font_small = nullptr;
    std::unordered_map<std::string, ImTextureID> icon_textures;

#if !defined(__APPLE__) && !defined(_WIN32)
    bool handle_event(const XEvent& event, Atom wm_delete);
#endif
    void scan_processes();
    bool has_selection() const;
    int default_selection() const;
    void draw_ui();
    void draw_process_row(ImDrawList* draw_list, int index, float row_width);
    void draw_injected_badge(ImDrawList* draw_list, ImVec2 right_mid);
};
}
