#include "injector_gui.h"
#include <windows.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <GL/gl.h>

namespace wraith {
bool InjectorGui::init_window() {
    if(!glfwInit()) {
        return false;
    }
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
    auto window = glfwCreateWindow(width, height, "Wraith Client", nullptr, nullptr);
    native_window = window;
    if(!window) {
        glfwTerminate();
        return false;
    }
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);
    return true;
}
void InjectorGui::shutdown_window() {
    if(native_context) {
        ImGui_ImplGlfw_Shutdown();
    }
    if(native_window) {
        glfwDestroyWindow(static_cast<GLFWwindow*>(native_window));
    }
    glfwTerminate();
}
void InjectorGui::run(const std::string& library) {
    library_path = library;
    scan_processes();
    auto window = static_cast<GLFWwindow*>(native_window);
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    native_context = window;
    while(!glfwWindowShouldClose(window)) {
        glfwPollEvents();
        if(state == State::Injected && Clock::now() - success_time > std::chrono::seconds(3)) {
            break;
        }
        glfwGetFramebufferSize(window, &width, &height);
        if(width == 0 || height == 0) {
            glfwWaitEventsTimeout(0.1);
            continue;
        }
        glViewport(0, 0, width, height);
        glClearColor(0.02f, 0.02f, 0.05f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();
        draw_ui();
        ImGui::Render();
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(window);
    }
    ImGui_ImplGlfw_Shutdown();
    native_context = nullptr;
}
}
