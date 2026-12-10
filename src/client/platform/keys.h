#pragma once
#if defined(__APPLE__) || defined(_WIN32)
using KeySym = unsigned long;
using KeyCode = unsigned char;
using Display = void;
using Window = unsigned long;
constexpr KeySym NoSymbol = 0;
constexpr KeySym XK_BackSpace = 65288;
constexpr KeySym XK_Tab = 65289;
constexpr KeySym XK_Return = 65293;
constexpr KeySym XK_Escape = 65307;
constexpr KeySym XK_Delete = 65535;
constexpr KeySym XK_Insert = 65379;
constexpr KeySym XK_Home = 65360;
constexpr KeySym XK_Left = 65361;
constexpr KeySym XK_Up = 65362;
constexpr KeySym XK_Right = 65363;
constexpr KeySym XK_Down = 65364;
constexpr KeySym XK_End = 65367;
constexpr KeySym XK_Shift_L = 65505;
constexpr KeySym XK_Shift_R = 65506;
constexpr KeySym XK_Control_L = 65507;
constexpr KeySym XK_Control_R = 65508;
constexpr KeySym XK_Caps_Lock = 65509;
constexpr KeySym XK_Alt_L = 65513;
constexpr KeySym XK_Alt_R = 65514;
constexpr KeySym XK_Super_L = 65515;
constexpr KeySym XK_Super_R = 65516;
constexpr KeySym XK_F1 = 65470;
constexpr KeySym XK_F12 = 65481;
constexpr KeySym XK_space = 32;
constexpr KeySym XK_grave = 96;
constexpr KeySym XK_minus = 45;
constexpr KeySym XK_equal = 61;
constexpr KeySym XK_bracketleft = 91;
constexpr KeySym XK_bracketright = 93;
constexpr KeySym XK_backslash = 92;
constexpr KeySym XK_semicolon = 59;
constexpr KeySym XK_apostrophe = 39;
constexpr KeySym XK_comma = 44;
constexpr KeySym XK_period = 46;
constexpr KeySym XK_slash = 47;
constexpr KeySym XK_a = 97;
constexpr KeySym XK_z = 122;
constexpr KeySym XK_A = 65;
constexpr KeySym XK_Z = 90;
constexpr KeySym XK_0 = 48;
constexpr KeySym XK_9 = 57;
namespace wraith::native {
void install_input();
void remove_input();
void query_keys(char* keys);
KeySym keysym(int key_code, bool shift_pressed);
KeyCode keycode(KeySym key);
void pointer(int& x, int& y, unsigned int& button_mask);
float scroll();
bool focused();
}
#else
#include <X11/Xlib.h>
#include <X11/keysym.h>
#endif
