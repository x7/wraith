#pragma once

#include "../platform/platform.h"

#include <atomic>
#include <chrono>
#include <string>
#include <unordered_map>
#include <vector>

#include <imgui.h>

#include <X11/Xlib.h>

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

    Display* display = nullptr;
    Window window = 0;
    void* glx_context = nullptr;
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
    std::atomic<bool> inject_done{false};
    std::atomic<bool> inject_result{false};

    ImFont* font_title = nullptr;
    ImFont* font_bold = nullptr;
    ImFont* font_main = nullptr;
    ImFont* font_small = nullptr;
    std::unordered_map<std::string, ImTextureID> icon_textures;

    bool handle_event(const XEvent& event, Atom wm_delete);
    void scan_processes();
    bool has_selection() const;
    void draw_ui();
    void draw_process_row(ImDrawList* draw_list, int index, float row_width);
};
}
