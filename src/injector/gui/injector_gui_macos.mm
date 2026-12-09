#include "injector_gui.h"
#import <Cocoa/Cocoa.h>
#import <OpenGL/gl3.h>
#include <imgui_impl_osx.h>
#include <imgui_impl_opengl3.h>
#include <thread>

namespace wraith {
bool InjectorGui::init_window() {
    native_pool = [[NSAutoreleasePool alloc] init];
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    NSWindow* window =
        [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, width, height)
                                    styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable
                                      backing:NSBackingStoreBuffered
                                        defer:NO];
    [window setReleasedWhenClosed:NO];
    [window setTitle:@"Wraith Injector"];
    [window center];
    NSOpenGLPixelFormatAttribute attributes[] = {NSOpenGLPFAOpenGLProfile, NSOpenGLProfileVersion3_2Core, NSOpenGLPFADoubleBuffer,
        NSOpenGLPFAColorSize, 24, NSOpenGLPFAAlphaSize, 8, 0};
    NSOpenGLPixelFormat* pixel_format = [[NSOpenGLPixelFormat alloc] initWithAttributes:attributes];
    NSOpenGLContext* context = pixel_format ? [[NSOpenGLContext alloc] initWithFormat:pixel_format shareContext:nil] : nil;
    [pixel_format release];
    if(!context) {
        [window release];
        return false;
    }
    [[window contentView] setWantsBestResolutionOpenGLSurface:YES];
    [context setView:[window contentView]];
    [context makeCurrentContext];
    GLint swap_interval = 1;
    [context setValues:&swap_interval forParameter:NSOpenGLContextParameterSwapInterval];
    native_window = window;
    native_context = context;
    return true;
}

void InjectorGui::shutdown_window() {
    NSOpenGLContext* context = static_cast<NSOpenGLContext*>(native_context);
    [NSOpenGLContext clearCurrentContext];
    [context clearDrawable];
    [context release];
    NSWindow* window = static_cast<NSWindow*>(native_window);
    [window close];
    [window release];
    native_context = nullptr;
    native_window = nullptr;
    [static_cast<NSAutoreleasePool*>(native_pool) drain];
    native_pool = nullptr;
}

void InjectorGui::run(const std::string& library) {
    @autoreleasepool {
        NSWindow* window = static_cast<NSWindow*>(native_window);
        NSOpenGLContext* context = static_cast<NSOpenGLContext*>(native_context);
        NSView* view = [window contentView];
        library_path = library;
        scan_processes();
        ImGui_ImplOSX_Init(view);
        [NSApp finishLaunching];
        [window makeKeyAndOrderFront:nil];
        [NSApp activateIgnoringOtherApps:YES];
        bool window_open = true;
        while(window_open && [window isVisible]) {
            @autoreleasepool {
                NSEvent* event;
                while((event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                                  untilDate:[NSDate distantPast]
                                                     inMode:NSDefaultRunLoopMode
                                                    dequeue:YES])) {
                    if([event type] == NSEventTypeKeyDown && [event keyCode] == 53) {
                        window_open = false;
                    }
                    [NSApp sendEvent:event];
                }
                if(!window_open || ![window isVisible]) {
                    break;
                }
                [context makeCurrentContext];
                [context update];
                NSRect framebuffer_bounds = [view convertRectToBacking:[view bounds]];
                glViewport(0, 0, framebuffer_bounds.size.width, framebuffer_bounds.size.height);
                glClearColor(0.02f, 0.02f, 0.05f, 1.0f);
                glClear(GL_COLOR_BUFFER_BIT);
                ImGui_ImplOpenGL3_NewFrame();
                ImGui_ImplOSX_NewFrame(view);
                ImGui::NewFrame();
                draw_ui();
                ImGui::Render();
                ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
                [context flushBuffer];
                [NSApp updateWindows];
                if(state == State::Injected && Clock::now() - success_time > std::chrono::seconds(3)) {
                    window_open = false;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
            }
        }
        ImGui_ImplOSX_Shutdown();
    }
}
}
