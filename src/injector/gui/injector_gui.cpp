#include "injector_gui.h"
#include "client_icons.h"
#include "../../client/gui/fonts/quicksand_font.h"

#include <algorithm>
#include <cfloat>
#include <cstring>
#include "../../client/platform/dynamic.h"
#include <iostream>
#include <iterator>
#include <thread>

#if !defined(__APPLE__) && !defined(_WIN32)
#include <X11/Xutil.h>
#include <X11/keysym.h>
#endif

#include <imgui_impl_opengl3.h>
#include <imgui_impl_opengl3_loader.h>

namespace wraith {
namespace {
#if !defined(__APPLE__) && !defined(_WIN32)
using GLXContext = struct __GLXcontextRec*;
#endif

constexpr float kPad = 18.0f;
constexpr float kHeaderHeight = 50.0f;
constexpr float kRowHeight = 54.0f;
constexpr float kButtonHeight = 40.0f;
constexpr float kMinInjectMs = 600.0f;
constexpr auto kRescanEvery = std::chrono::milliseconds(800);
#ifdef _WIN32
constexpr const char* kFailMessage = "Injection failed. Check JVM architecture and process access.";
#elif defined(__APPLE__)
constexpr const char* kFailMessage = "Injection failed. Check debugger access and JVM architecture.";
#else
constexpr const char* kFailMessage = "Injection failed. Check ptrace_scope or run with more permissions.";
#endif

constexpr ImU32 kBackground = IM_COL32(11, 11, 12, 255);
constexpr ImU32 kTopBar = IM_COL32(15, 15, 17, 255);
constexpr ImU32 kPanel = IM_COL32(21, 21, 24, 255);
constexpr ImU32 kPanelHover = IM_COL32(29, 29, 33, 255);
constexpr ImU32 kBorder = IM_COL32(40, 40, 45, 255);
constexpr ImU32 kSelectedBorder = IM_COL32(205, 205, 212, 255);
constexpr ImU32 kText = IM_COL32(238, 238, 242, 255);
constexpr ImU32 kWhite = IM_COL32(255, 255, 255, 255);
constexpr ImU32 kMuted = IM_COL32(132, 132, 142, 255);
constexpr ImU32 kDim = IM_COL32(78, 78, 86, 255);
constexpr ImU32 kBusy = IM_COL32(150, 150, 158, 255);
constexpr ImU32 kGreen = IM_COL32(74, 222, 128, 255);
constexpr ImU32 kGreenFill = IM_COL32(22, 101, 52, 255);
constexpr ImU32 kRed = IM_COL32(248, 113, 113, 255);

#if !defined(__APPLE__) && !defined(_WIN32)
constexpr int kGlxNone = 0;
constexpr int kGlxRgba = 4;
constexpr int kGlxDoubleBuffer = 5;
constexpr int kGlxRedSize = 8;
constexpr int kGlxGreenSize = 9;
constexpr int kGlxBlueSize = 10;
constexpr int kGlxAlphaSize = 11;
constexpr int kGlxDepthSize = 12;

int kVisualAttributes[] = {
    kGlxRgba,
    kGlxDepthSize,
    24,
    kGlxDoubleBuffer,
    kGlxRedSize,
    8,
    kGlxGreenSize,
    8,
    kGlxBlueSize,
    8,
    kGlxAlphaSize,
    8,
    kGlxNone,
};

struct GlFunctions {
    void* library = nullptr;
    XVisualInfo* (*choose_visual)(Display*, int, int*) = nullptr;
    GLXContext (*create_context)(Display*, XVisualInfo*, GLXContext, int) = nullptr;
    int (*make_current)(Display*, XID, GLXContext) = nullptr;
    void (*destroy_context)(Display*, GLXContext) = nullptr;
    void (*swap_buffers)(Display*, XID) = nullptr;
};

#endif
struct ClientInfo {
    const char* launcher;
    const char* name;
    const unsigned char* icon;
};

const ClientInfo kClients[] = {
    {"Lunar", "Lunar Client", icon_lunar},
    {"Badlion", "Badlion Client", icon_badlion},
    {"CheatBreaker", "CheatBreaker", icon_cheatbreaker},
    {"OneClient", "OneClient", icon_oneclient},
    {"LabyMod", "LabyMod", icon_labymod},
    {"Forge", "Forge", icon_forge},
    {"Prism", "Prism Launcher", icon_prism},
    {"Vanilla", "Vanilla", icon_vanilla},
};

#if !defined(__APPLE__) && !defined(_WIN32)
GlFunctions gl;

template<typename T> void load(T& function, const char* name) {
    function = reinterpret_cast<T>(dlsym(gl.library, name));
}

void send_mouse_button(unsigned int button, bool down) {
    ImGuiIO& io = ImGui::GetIO();

    if(button == 1 || button == 3) {
        io.AddMouseButtonEvent(button == 1 ? 0 : 1, down);
    }

    if(down && (button == 4 || button == 5)) {
        io.AddMouseWheelEvent(0.0f, button == 4 ? 1.0f : -1.0f);
    }
}

#endif
const ClientInfo& client_for(const std::string& launcher) {
    auto found = std::find_if(std::begin(kClients), std::end(kClients), [&](const ClientInfo& client) {
        return launcher == client.launcher;
    });

    return found == std::end(kClients) ? kClients[std::size(kClients) - 1] : *found;
}

bool hovering(ImVec2 min, ImVec2 max) {
    ImVec2 mouse = ImGui::GetIO().MousePos;

    return mouse.x >= min.x && mouse.x <= max.x && mouse.y >= min.y && mouse.y <= max.y;
}

ImVec2 measure(ImFont* font, const char* text) {
    return font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, text);
}

void put(ImDrawList* draw_list, ImFont* font, ImVec2 pos, ImU32 color, const char* text, float wrap_width = 0.0f) {
    draw_list->AddText(font, font->FontSize, pos, color, text, nullptr, wrap_width);
}

void spinner(ImDrawList* draw_list, ImVec2 center, float radius, ImU32 color) {
    float start = static_cast<float>(ImGui::GetTime()) * 6.0f;
    draw_list->PathArcTo(center, radius, start, start + 4.2f, 20);
    draw_list->PathStroke(color, 0, 2.0f);
}

ImFont* add_font(const unsigned char* data, unsigned int size, float pixels) {
    ImFontConfig config;
    config.FontDataOwnedByAtlas = false;

    return ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(data), static_cast<int>(size), pixels, &config);
}
}

InjectorGui::~InjectorGui() {
    if(ImGui::GetCurrentContext()) {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui::DestroyContext();
    }

#if defined(__APPLE__) || defined(_WIN32)
    shutdown_window();
#else
    if(display && glx_context && gl.destroy_context) {
        gl.make_current(display, 0, nullptr);
        gl.destroy_context(display, static_cast<GLXContext>(glx_context));
    }

    if(display && window) {
        XDestroyWindow(display, window);
    }

    if(display) {
        XCloseDisplay(display);
    }

    if(gl.library) {
        dlclose(gl.library);
    }

    gl = {};
#endif
}

bool InjectorGui::init() {
#if defined(__APPLE__) || defined(_WIN32)
    if(!init_window()) {
        return false;
    }
#else
    gl.library = dlopen("libGL.so.1", RTLD_LAZY);
    gl.library = gl.library ? gl.library : dlopen("libGL.so", RTLD_LAZY);

    if(!gl.library) {
        std::cerr << "[Wraith] Could not load libGL" << std::endl;

        return false;
    }

    load(gl.choose_visual, "glXChooseVisual");
    load(gl.create_context, "glXCreateContext");
    load(gl.make_current, "glXMakeCurrent");
    load(gl.destroy_context, "glXDestroyContext");
    load(gl.swap_buffers, "glXSwapBuffers");

    if(!gl.choose_visual || !gl.create_context || !gl.make_current || !gl.swap_buffers) {
        std::cerr << "[Wraith] Missing GL functions" << std::endl;

        return false;
    }

    display = XOpenDisplay(nullptr);

    if(!display) {
        std::cerr << "[Wraith] Cannot open X display" << std::endl;

        return false;
    }

    int screen = DefaultScreen(display);
    XVisualInfo* visual = gl.choose_visual(display, screen, kVisualAttributes);

    if(!visual) {
        std::cerr << "[Wraith] No suitable visual" << std::endl;

        return false;
    }

    Window root = RootWindow(display, screen);
    XSetWindowAttributes attributes;
    std::memset(&attributes, 0, sizeof(attributes));
    attributes.colormap = XCreateColormap(display, root, visual->visual, AllocNone);
    attributes.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | StructureNotifyMask;
    window = XCreateWindow(
        display, root, 0, 0, width, height, 0, visual->depth, InputOutput, visual->visual, CWColormap | CWEventMask, &attributes);
    glx_context = gl.create_context(display, visual, nullptr, True);
    XFree(visual);

    Atom wm_delete = XInternAtom(display, "WM_DELETE_WINDOW", False);
    XStoreName(display, window, "Wraith Client");
    XMoveWindow(display, window, (DisplayWidth(display, screen) - width) / 2, (DisplayHeight(display, screen) - height) / 2);
    XSetWMProtocols(display, window, &wm_delete, 1);
    XMapWindow(display, window);
    XFlush(display);

    if(!glx_context) {
        std::cerr << "[Wraith] Failed to create GL context" << std::endl;

        return false;
    }

    gl.make_current(display, window, static_cast<GLXContext>(glx_context));

#endif
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();

    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));

    font_small = add_font(quicksand_medium_ttf, quicksand_medium_ttf_size, 13.0f);
    font_main = add_font(quicksand_medium_ttf, quicksand_medium_ttf_size, 15.0f);
    font_bold = add_font(quicksand_bold_ttf, quicksand_bold_ttf_size, 15.0f);
    font_title = add_font(quicksand_bold_ttf, quicksand_bold_ttf_size, 19.0f);

    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 0.0f;
    style.WindowBorderSize = 0.0f;
    style.WindowPadding = ImVec2(0, 0);
    style.ScrollbarSize = 4.0f;
    style.ScrollbarRounding = 4.0f;
    style.Colors[ImGuiCol_WindowBg] = ImVec4(0, 0, 0, 0);
    style.Colors[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    style.Colors[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    style.Colors[ImGuiCol_ScrollbarGrab] = ImVec4(1, 1, 1, 0.12f);
    style.Colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(1, 1, 1, 0.2f);
    style.Colors[ImGuiCol_ScrollbarGrabActive] = ImVec4(1, 1, 1, 0.3f);
#ifdef __APPLE__
    ImGui_ImplOpenGL3_Init("#version 150");
#else
    ImGui_ImplOpenGL3_Init("#version 130");
#endif

    for(const ClientInfo& client : kClients) {
        GLuint texture = 0;
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 32, 32, 0, GL_RGBA, GL_UNSIGNED_BYTE, client.icon);
        icon_textures[client.launcher] = reinterpret_cast<ImTextureID>(static_cast<intptr_t>(texture));
    }

    return true;
}

#if !defined(__APPLE__) && !defined(_WIN32)
bool InjectorGui::handle_event(const XEvent& event, Atom wm_delete) {
    XKeyEvent key_event = event.xkey;
    Window child = 0;

    switch(event.type) {
    case ClientMessage:
        return static_cast<Atom>(event.xclient.data.l[0]) != wm_delete;
    case ConfigureNotify:
        width = event.xconfigure.width;
        height = event.xconfigure.height;
        break;
    case MotionNotify:
        ImGui::GetIO().AddMousePosEvent(static_cast<float>(event.xmotion.x), static_cast<float>(event.xmotion.y));

        if(dragging) {
            XMoveWindow(display, window, window_start_x + event.xmotion.x_root - drag_start_x,
                window_start_y + event.xmotion.y_root - drag_start_y);
        }

        break;
    case ButtonPress:
        send_mouse_button(event.xbutton.button, true);

        if(event.xbutton.button == 1 && event.xbutton.y < 50) {
            dragging = true;
            drag_start_x = event.xbutton.x_root;
            drag_start_y = event.xbutton.y_root;
            XTranslateCoordinates(display, window, DefaultRootWindow(display), 0, 0, &window_start_x, &window_start_y, &child);
        }

        break;
    case ButtonRelease:
        send_mouse_button(event.xbutton.button, false);
        dragging = dragging && event.xbutton.button != 1;
        break;
    case KeyPress:
        return XLookupKeysym(&key_event, 0) != XK_Escape;
    }

    return true;
}

void InjectorGui::run(const std::string& library) {
    library_path = library;
    scan_processes();

    Atom wm_delete = XInternAtom(display, "WM_DELETE_WINDOW", False);
    bool running = true;

    while(running) {
        while(running && XPending(display)) {
            XEvent event;
            XNextEvent(display, &event);
            running = handle_event(event, wm_delete);
        }

        bool finished = state == State::Injected && Clock::now() - success_time > std::chrono::seconds(3);
        running = running && !finished;

        glViewport(0, 0, width, height);
        glClearColor(0.02f, 0.02f, 0.05f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui::GetIO().DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));
        ImGui_ImplOpenGL3_NewFrame();
        ImGui::NewFrame();
        draw_ui();
        ImGui::Render();
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        gl.swap_buffers(display, window);
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
}

#endif
void InjectorGui::scan_processes() {
    processes = platform::find_minecraft();
    selected = default_selection();
    state = State::SelectProcess;
}

int InjectorGui::default_selection() const {
    int open = -1;
    int count = 0;

    for(int idx = 0; idx < static_cast<int>(processes.size()); idx++) {
        if(!processes[idx].injected) {
            open = idx;
            count++;
        }
    }

    return count == 1 ? open : -1;
}

bool InjectorGui::has_selection() const {
    return selected >= 0 && selected < static_cast<int>(processes.size());
}

void InjectorGui::draw_ui() {
    Clock::time_point now = Clock::now();
    bool rescan = state == State::SelectProcess && now - last_rescan > kRescanEvery;
    std::vector<platform::McProcess> found = rescan ? platform::find_minecraft() : processes;
    bool changed = found.size() != processes.size();

    for(size_t i = 0; !changed && i < found.size(); i++) {
        changed = found[i].pid != processes[i].pid || found[i].injected != processes[i].injected;
    }

    if(rescan) {
        last_rescan = now;
    }

    if(changed) {
        int previous_pid = has_selection() ? processes[selected].pid : -1;
        auto previous = std::find_if(found.begin(), found.end(), [&](const platform::McProcess& process) {
            return process.pid == previous_pid && !process.injected;
        });

        processes = std::move(found);
        selected = previous == processes.end() ? default_selection() : static_cast<int>(previous - processes.begin());
    }

    float elapsed_ms = std::chrono::duration<float, std::milli>(now - inject_start_time).count();

    if(state == State::Injecting && injection->done && elapsed_ms >= kMinInjectMs) {
        state = injection->success ? State::Injected : State::Failed;
        success_time = now;
    }

    ImVec2 size(static_cast<float>(width), static_cast<float>(height));
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollWithMouse |
                             ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings;

    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(size);
    ImGui::Begin("##wraith_injector", nullptr, flags);

    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    draw_list->AddRectFilled(ImVec2(0, 0), size, kBackground);
    draw_list->AddRectFilled(ImVec2(0, 0), ImVec2(size.x, kHeaderHeight), kTopBar);
    draw_list->AddLine(ImVec2(0, kHeaderHeight), ImVec2(size.x, kHeaderHeight), kBorder);
    put(draw_list, font_title, ImVec2(kPad, 14.0f), kText, "Wraith");
    put(draw_list, font_small, ImVec2(kPad + measure(font_title, "Wraith").x + 6.0f, 20.0f), kDim, "injector");

    float right = width - kPad;
    float top = kHeaderHeight + 16.0f;
    std::string count = std::to_string(processes.size());
    put(draw_list, font_small, ImVec2(kPad, top), kDim, "INSTANCES");
    put(draw_list, font_small, ImVec2(right - measure(font_small, count.c_str()).x, top), kDim, count.c_str());

    bool has_status = state == State::Injected || state == State::Failed;
    ImVec2 list_min(kPad, top + font_small->FontSize + 10.0f);
    ImVec2 list_max(right, height - kPad - kButtonHeight - (has_status ? 70.0f : 14.0f));

    if(processes.empty()) {
        const char* title = "No Minecraft found";
        const char* hint = "Start the game and it'll show up here.";
        ImVec2 center((list_min.x + list_max.x) * 0.5f, (list_min.y + list_max.y) * 0.5f);
        draw_list->AddRect(list_min, list_max, kBorder, 8.0f);
        spinner(draw_list, ImVec2(center.x, center.y - 32.0f), 10.0f, kMuted);
        put(draw_list, font_bold, ImVec2(center.x - measure(font_bold, title).x * 0.5f, center.y - 8.0f), kText, title);
        put(draw_list, font_small, ImVec2(center.x - measure(font_small, hint).x * 0.5f, center.y + 14.0f), kMuted, hint);
    }

    if(!processes.empty()) {
        ImGui::SetCursorScreenPos(list_min);
        ImGui::BeginChild("##instances", ImVec2(list_max.x - list_min.x, list_max.y - list_min.y), false);
    }

    for(int i = 0; i < static_cast<int>(processes.size()); i++) {
        draw_process_row(ImGui::GetWindowDrawList(), i, list_max.x - list_min.x);
    }

    if(!processes.empty()) {
        ImGui::EndChild();
    }

    bool retry = state == State::Failed;
    bool can_click = (state == State::SelectProcess && has_selection()) || retry;
    bool all_injected = !processes.empty() && std::all_of(processes.begin(), processes.end(), [](const platform::McProcess& process) {
        return process.injected;
    });
    std::string label = all_injected ? "Already injected" : "Select an instance";

    if(has_selection()) {
        label = std::string("Inject into ") + client_for(processes[selected].launcher).name;
    }

    ImVec2 button_min(kPad, height - kPad - kButtonHeight);
    ImVec2 button_max(width - kPad, height - kPad);
    ImVec2 status_pos(kPad, button_min.y - 22.0f);
    bool button_hovered = can_click && hovering(button_min, button_max);
    ImU32 fill = can_click ? (button_hovered ? kWhite : kText) : kPanel;
    ImU32 text_color = can_click ? kBackground : kMuted;
    float icon_width = 0.0f;

    if(state == State::Injecting) {
        label = "Injecting...";
        fill = kBusy;
        text_color = kBackground;
        icon_width = 22.0f;
    }

    if(state == State::Injected) {
        label = "Injected";
        fill = kGreenFill;
        text_color = kText;
        icon_width = 22.0f;
        put(draw_list, font_small, status_pos, kGreen, "Injected. Press Right Shift in game to open the menu.", width - kPad * 2.0f);
    }

    if(retry) {
        label = "Retry";
        const char* error = injection->error.empty() ? kFailMessage : injection->error.c_str();
        put(draw_list, font_small, ImVec2(kPad, button_min.y - 58.0f), kRed, error, width - kPad * 2.0f);
        if(hovering(ImVec2(kPad, button_min.y - 60.0f), button_min)) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(440.0f);
            ImGui::TextUnformatted(error);
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }

    ImVec2 label_size = measure(font_bold, label.c_str());
    float group_x = (button_min.x + button_max.x - label_size.x - icon_width) * 0.5f;
    float mid_y = (button_min.y + button_max.y) * 0.5f;
    ImVec2 check_center(group_x + 7.0f, mid_y);
    ImVec2 check_corner(check_center.x - 6.0f * 0.3f, check_center.y + 6.0f * 0.7f);
    draw_list->AddRectFilled(button_min, button_max, fill, 8.0f);

    if(!can_click && state == State::SelectProcess) {
        draw_list->AddRect(button_min, button_max, kBorder, 8.0f);
    }

    if(state == State::Injecting) {
        spinner(draw_list, check_center, 7.0f, kBackground);
    }

    if(state == State::Injected) {
        draw_list->AddLine(ImVec2(check_center.x - 6.0f, check_center.y), check_corner, kText, 2.0f);
        draw_list->AddLine(check_corner, ImVec2(check_center.x + 6.0f, check_center.y - 6.0f * 0.6f), kText, 2.0f);
    }

    put(draw_list, font_bold, ImVec2(group_x + icon_width, mid_y - label_size.y * 0.5f), text_color, label.c_str());

    if(button_hovered) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }

    bool pressed = button_hovered && ImGui::IsMouseClicked(0);

    if(pressed && retry) {
        scan_processes();
    }

    if(pressed && !retry) {
        int pid = processes[selected].pid;
        state = State::Injecting;
        injection = std::make_shared<InjectionResult>();
        inject_start_time = Clock::now();

        std::thread([result = injection, pid, library = library_path]() {
            result->success = platform::inject(pid, library);
            if(!result->success) {
                result->error = platform::injection_error();
            }
            result->done = true;
        }).detach();
    }

    draw_list->AddRect(ImVec2(0, 0), size, kBorder);
    ImGui::End();
}

void InjectorGui::draw_injected_badge(ImDrawList* draw_list, ImVec2 right_mid) {
    const char* text = "Injected";
    ImVec2 text_size = measure(font_small, text);
    ImVec2 badge_min(right_mid.x - text_size.x - 34.0f, right_mid.y - 11.0f);
    ImVec2 badge_max(right_mid.x, right_mid.y + 11.0f);
    ImVec2 tick(badge_min.x + 13.0f, right_mid.y);
    ImVec2 corner(tick.x - 1.2f, tick.y + 3.0f);
    draw_list->AddRectFilled(badge_min, badge_max, kGreenFill, 11.0f);
    draw_list->AddLine(ImVec2(tick.x - 4.0f, tick.y), corner, kGreen, 1.8f);
    draw_list->AddLine(corner, ImVec2(tick.x + 4.0f, tick.y - 3.0f), kGreen, 1.8f);
    put(draw_list, font_small, ImVec2(badge_min.x + 23.0f, right_mid.y - text_size.y * 0.5f), kGreen, text);
}

void InjectorGui::draw_process_row(ImDrawList* draw_list, int index, float row_width) {
    const platform::McProcess& proc = processes[index];
    const ClientInfo& client = client_for(proc.launcher);
    ImVec2 row_min = ImGui::GetCursorScreenPos();
    ImVec2 row_max(row_min.x + row_width, row_min.y + kRowHeight);
    bool active = selected == index;
    bool hovered = state == State::SelectProcess && !proc.injected && hovering(row_min, row_max) && ImGui::IsWindowHovered();
    float mid_y = (row_min.y + row_max.y) * 0.5f;
    ImU32 tint = proc.injected ? IM_COL32(255, 255, 255, 90) : kWhite;

    draw_list->AddRectFilled(row_min, row_max, active || hovered ? kPanelHover : kPanel, 8.0f);
    draw_list->AddRect(row_min, row_max, active ? kSelectedBorder : kBorder, 8.0f, 0, active ? 1.5f : 1.0f);

    ImVec2 icon_min(row_min.x + 11.0f, mid_y - 16.0f);
    ImVec2 icon_max(row_min.x + 43.0f, mid_y + 16.0f);
    draw_list->AddImageRounded(icon_textures[client.launcher], icon_min, icon_max, ImVec2(0, 0), ImVec2(1, 1), tint, 7.0f);

    std::string version = proc.version.empty() ? "Unknown version" : proc.version;
    std::string details = "Minecraft " + version + "  \xC2\xB7  PID " + std::to_string(proc.pid);
    float text_x = icon_max.x + 12.0f;
    put(draw_list, font_bold, ImVec2(text_x, mid_y - 17.0f), proc.injected ? kDim : kText, client.name);
    put(draw_list, font_small, ImVec2(text_x, mid_y + 2.0f), proc.injected ? kDim : kMuted, details.c_str());

    if(proc.injected) {
        float name_mid = mid_y - 17.0f + font_bold->FontSize * 0.55f;
        draw_list->AddLine(ImVec2(text_x - 2.0f, name_mid), ImVec2(text_x + measure(font_bold, client.name).x + 2.0f, name_mid), kMuted, 1.5f);
        draw_injected_badge(draw_list, ImVec2(row_max.x - 12.0f, mid_y));
        ImGui::Dummy(ImVec2(row_width, kRowHeight + 6.0f));

        return;
    }

    ImVec2 radio(row_max.x - 22.0f, mid_y);
    draw_list->AddCircle(radio, 8.0f, active ? kText : kDim, 24, 1.5f);

    if(active) {
        draw_list->AddCircleFilled(radio, 4.5f, kText, 24);
    }

    if(hovered && ImGui::IsMouseClicked(0)) {
        selected = index;
    }

    ImGui::Dummy(ImVec2(row_width, kRowHeight + 6.0f));
}
}
