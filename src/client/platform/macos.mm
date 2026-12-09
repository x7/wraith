#include "keys.h"
#include "desktop.h"

#import <Cocoa/Cocoa.h>
#import <OpenGL/OpenGL.h>
#include <IOKit/hidsystem/IOLLEvent.h>
#include <atomic>
#include <cstring>

namespace wraith::native {
namespace {
std::atomic<bool> pressed_keys[128];
std::atomic<bool> mouse_buttons[3];
std::atomic<double> mouse_x{0};
std::atomic<double> mouse_y{0};
std::atomic<double> pending_scroll{0};
std::atomic<bool> mouse_position_known{false};
id input_monitor = nil;

const KeySym key_symbols[128] = {'a', 's', 'd', 'f', 'h', 'g', 'z', 'x', 'c', 'v', 0, 'b', 'q', 'w', 'e', 'r', 'y', 't', '1', '2', '3', '4',
    '6', '5', '=', '9', '7', '-', '8', '0', ']', 'o', 'u', '[', 'i', 'p', XK_Return, 'l', 'j', '\'', 'k', ';', '\\', ',', '/', 'n', 'm',
    '.', XK_Tab, ' ', '`', XK_BackSpace, 0, XK_Escape, XK_Super_R, XK_Super_L, XK_Shift_L, XK_Caps_Lock, XK_Alt_L, XK_Control_L, XK_Shift_R,
    XK_Alt_R, XK_Control_R, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xffc2,
    0xffc3, 0xffc4, 0xffc0, 0xffc5, 0xffc6, 0, 0xffc8, 0, 0xffca, 0, 0xffcb, 0, 0xffc7, 0, 0xffc9, 0, 0xffcc, XK_Insert, XK_Home, 0xff55,
    XK_Delete, 0xffc1, XK_End, 0xffbf, 0xff56, 0xffbe, XK_Left, XK_Right, XK_Down, XK_Up, 0};

void clear_pressed_inputs() {
    for(auto& key : pressed_keys) {
        key = false;
    }

    for(auto& button : mouse_buttons) {
        button = false;
    }
}

NSUInteger modifier_mask(KeySym key) {
    switch(key) {
    case XK_Shift_L:
        return NX_DEVICELSHIFTKEYMASK;
    case XK_Shift_R:
        return NX_DEVICERSHIFTKEYMASK;
    case XK_Control_L:
        return NX_DEVICELCTLKEYMASK;
    case XK_Control_R:
        return NX_DEVICERCTLKEYMASK;
    case XK_Alt_L:
        return NX_DEVICELALTKEYMASK;
    case XK_Alt_R:
        return NX_DEVICERALTKEYMASK;
    case XK_Super_L:
        return NX_DEVICELCMDKEYMASK;
    case XK_Super_R:
        return NX_DEVICERCMDKEYMASK;
    default:
        return 0;
    }
}

void update_keyboard(NSEvent* event) {
    unsigned int key_code = [event keyCode];

    if(key_code >= 128) {
        return;
    }

    if([event type] == NSEventTypeFlagsChanged) {
        NSUInteger mask = modifier_mask(key_symbols[key_code]);
        pressed_keys[key_code] = ([event modifierFlags] & mask) != 0;
    } else {
        pressed_keys[key_code] = [event type] == NSEventTypeKeyDown;
    }
}

void update_mouse(NSEvent* event) {
    NSEventType event_type = [event type];
    NSPoint position = [event locationInWindow];
    mouse_x = position.x;
    mouse_y = position.y;
    mouse_position_known = true;

    switch(event_type) {
    case NSEventTypeLeftMouseDown:
    case NSEventTypeLeftMouseUp:
        mouse_buttons[0] = event_type == NSEventTypeLeftMouseDown;
        break;
    case NSEventTypeRightMouseDown:
    case NSEventTypeRightMouseUp:
        mouse_buttons[1] = event_type == NSEventTypeRightMouseDown;
        break;
    case NSEventTypeOtherMouseDown:
    case NSEventTypeOtherMouseUp:
        mouse_buttons[2] = event_type == NSEventTypeOtherMouseDown;
        break;
    case NSEventTypeScrollWheel: {
        double distance = [event scrollingDeltaY] * ([event hasPreciseScrollingDeltas] ? 0.1 : 1.0);
        double previous_scroll = pending_scroll.load();

        while(!pending_scroll.compare_exchange_weak(previous_scroll, previous_scroll + distance)) {
        }

        break;
    }
    default:
        break;
    }
}
}

void open_folder(const std::string& path) {
    std::string folder_path = path;

    dispatch_async(dispatch_get_main_queue(), ^{
      @autoreleasepool {
          NSString* folder_name = [NSString stringWithUTF8String:folder_path.c_str()];

          if(folder_name) {
              NSURL* folder_url = [NSURL fileURLWithPath:folder_name isDirectory:YES];
              [[NSWorkspace sharedWorkspace] openURL:folder_url];
          }
      }
    });
}

void install_input() {
    if(input_monitor) {
        return;
    }

    NSEventMask input_events = NSEventMaskKeyDown | NSEventMaskKeyUp | NSEventMaskFlagsChanged | NSEventMaskLeftMouseDown |
                               NSEventMaskLeftMouseUp | NSEventMaskRightMouseDown | NSEventMaskRightMouseUp | NSEventMaskOtherMouseDown |
                               NSEventMaskOtherMouseUp | NSEventMaskMouseMoved | NSEventMaskLeftMouseDragged |
                               NSEventMaskRightMouseDragged | NSEventMaskOtherMouseDragged | NSEventMaskScrollWheel;

    input_monitor = [NSEvent addLocalMonitorForEventsMatchingMask:input_events
                                                          handler:^NSEvent*(NSEvent* event) {
                                                            NSEventType event_type = [event type];

                                                            if(event_type == NSEventTypeKeyDown || event_type == NSEventTypeKeyUp ||
                                                                event_type == NSEventTypeFlagsChanged) {
                                                                update_keyboard(event);
                                                            } else {
                                                                update_mouse(event);
                                                            }

                                                            return event;
                                                          }];
}

void remove_input() {
    if(input_monitor) {
        [NSEvent removeMonitor:input_monitor];
    }

    input_monitor = nil;
    clear_pressed_inputs();
    mouse_position_known = false;
    pending_scroll = 0;
}

void query_keys(char* keys) {
    std::memset(keys, 0, 32);

    for(int key_code = 0; key_code < 128; key_code++) {
        if(pressed_keys[key_code]) {
            keys[key_code / 8] |= 1 << (key_code % 8);
        }
    }
}

KeySym keysym(int key_code, bool shift_pressed) {
    KeySym key = key_code >= 0 && key_code < 128 ? key_symbols[key_code] : 0;

    if(shift_pressed && key >= 'a' && key <= 'z') {
        return key - 'a' + 'A';
    }

    const char* unshifted_keys = "1234567890-=[]\\;',./`";
    const char* shifted_keys = "!@#$%^&*()_+{}|:\"<>?~";
    const char* match = key > 0 && key < 128 ? std::strchr(unshifted_keys, static_cast<char>(key)) : nullptr;

    return shift_pressed && match ? shifted_keys[match - unshifted_keys] : key;
}

KeyCode keycode(KeySym key) {
    if(key >= 'A' && key <= 'Z') {
        key += 'a' - 'A';
    }

    for(int key_code = 0; key_code < 128; key_code++) {
        if(key && key_symbols[key_code] == key) {
            return key_code;
        }
    }

    return 255;
}

bool focused() {
    bool game_active = [NSApp isActive];

    if(!game_active) {
        clear_pressed_inputs();
    }

    return game_active;
}

float scroll() {
    return static_cast<float>(pending_scroll.exchange(0));
}

void pointer(int& x, int& y, unsigned int& button_mask) {
    @autoreleasepool {
        NSView* view = [[NSOpenGLContext currentContext] view];
        NSWindow* window = [view window];
        NSPoint window_position = mouse_position_known ? NSMakePoint(mouse_x, mouse_y) : [window mouseLocationOutsideOfEventStream];
        NSPoint position = [view convertPoint:window_position fromView:nil];
        NSRect bounds = [view bounds];
        NSRect pixels = [view convertRectToBacking:bounds];
        x = bounds.size.width ? position.x * pixels.size.width / bounds.size.width : 0;
        y = bounds.size.height ? (bounds.size.height - position.y) * pixels.size.height / bounds.size.height : 0;
        button_mask = (mouse_buttons[0] ? 1 : 0) | (mouse_buttons[2] ? 2 : 0) | (mouse_buttons[1] ? 4 : 0);
    }
}
}
