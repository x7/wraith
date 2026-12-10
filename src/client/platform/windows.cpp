#include "keys.h"
#include "desktop.h"
#include "../gui/gui.h"
#include <windows.h>
#include <shellapi.h>
#include <atomic>
#include <cstring>

namespace wraith::native {
namespace {
HWND game_window = nullptr;
WNDPROC original_proc = nullptr;
std::atomic<float> wheel{0};
LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    bool visible = Gui::instance().is_visible();
    if(visible && message == WM_MOUSEWHEEL) {
        wheel.fetch_add(static_cast<float>(GET_WHEEL_DELTA_WPARAM(wparam)) / WHEEL_DELTA);
    }
    if(visible && ((message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) || (message >= WM_KEYFIRST && message <= WM_KEYLAST) ||
                      message == WM_INPUT)) {
        return 0;
    }
    return CallWindowProcW(original_proc, window, message, wparam, lparam);
}
}
KeyCode keycode(KeySym key) {
    if(key >= XK_F1 && key <= XK_F12) {
        return static_cast<KeyCode>(VK_F1 + key - XK_F1);
    }
    if(key >= 'a' && key <= 'z') {
        return static_cast<KeyCode>(key - 'a' + 'A');
    }
    if(key >= '0' && key <= '9') {
        return static_cast<KeyCode>(key);
    }
    switch(key) {
    case XK_Shift_L:
        return VK_LSHIFT;
    case XK_Shift_R:
        return VK_RSHIFT;
    case XK_Control_L:
        return VK_LCONTROL;
    case XK_Control_R:
        return VK_RCONTROL;
    case XK_Alt_L:
        return VK_LMENU;
    case XK_Alt_R:
        return VK_RMENU;
    case XK_Super_L:
        return VK_LWIN;
    case XK_Super_R:
        return VK_RWIN;
    case XK_BackSpace:
        return VK_BACK;
    case XK_Tab:
        return VK_TAB;
    case XK_Return:
        return VK_RETURN;
    case XK_Escape:
        return VK_ESCAPE;
    case XK_Delete:
        return VK_DELETE;
    case XK_Insert:
        return VK_INSERT;
    case XK_Home:
        return VK_HOME;
    case XK_End:
        return VK_END;
    case XK_Left:
        return VK_LEFT;
    case XK_Right:
        return VK_RIGHT;
    case XK_Up:
        return VK_UP;
    case XK_Down:
        return VK_DOWN;
    case XK_Caps_Lock:
        return VK_CAPITAL;
    default: {
        SHORT code = VkKeyScanA(static_cast<char>(key));
        return code == -1 ? 255 : static_cast<KeyCode>(code & 255);
    }
    }
}
KeySym keysym(int code, bool shift) {
    if(code >= VK_F1 && code <= VK_F12) {
        return XK_F1 + code - VK_F1;
    }
    const KeySym special[] = {XK_Shift_L, XK_Shift_R, XK_Control_L, XK_Control_R, XK_Alt_L, XK_Alt_R, XK_Super_L, XK_Super_R, XK_BackSpace,
        XK_Tab, XK_Return, XK_Escape, XK_Delete, XK_Insert, XK_Home, XK_End, XK_Left, XK_Right, XK_Up, XK_Down, XK_Caps_Lock};
    for(KeySym key : special) {
        if(keycode(key) == code) {
            return key;
        }
    }
    BYTE state[256]{};
    state[VK_SHIFT] = shift ? 0x80 : 0;
    WORD text = 0;
    return ToAscii(code, MapVirtualKeyW(code, MAPVK_VK_TO_VSC), state, &text, 0) == 1 ? text & 255 : NoSymbol;
}
void install_input() {
    game_window = WindowFromDC(wglGetCurrentDC());
    if(game_window && !original_proc) {
        original_proc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(game_window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(window_proc)));
    }
}
void remove_input() {
    if(game_window && original_proc) {
        SetWindowLongPtrW(game_window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(original_proc));
    }
    original_proc = nullptr;
    game_window = nullptr;
    wheel.store(0);
}
void query_keys(char* keys) {
    // Installation runs before an OpenGL context is current. Capture its window on the render thread.
    if(!game_window) {
        install_input();
    }
    std::memset(keys, 0, 32);
    if(!focused()) {
        return;
    }
    for(int code = 0; code < 255; ++code) {
        if(GetAsyncKeyState(code) & 0x8000) {
            keys[code / 8] |= 1 << (code % 8);
        }
    }
}
void pointer(int& x, int& y, unsigned int& mask) {
    POINT point{};
    GetCursorPos(&point);
    if(game_window) {
        ScreenToClient(game_window, &point);
    }
    x = point.x;
    y = point.y;
    mask = 0;
    if(focused()) {
        if(GetAsyncKeyState(VK_LBUTTON) & 0x8000) {
            mask |= 1;
        }
        if(GetAsyncKeyState(VK_MBUTTON) & 0x8000) {
            mask |= 2;
        }
        if(GetAsyncKeyState(VK_RBUTTON) & 0x8000) {
            mask |= 4;
        }
    }
}
float scroll() {
    return wheel.exchange(0);
}
bool focused() {
    return game_window && GetForegroundWindow() == GetAncestor(game_window, GA_ROOT);
}
void open_folder(const std::string& path) {
    ShellExecuteA(nullptr, "open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
}
