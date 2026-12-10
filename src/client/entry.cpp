#include "config/config_manager.h"
#include "core/log.h"
#include "hooks/gl_hook.h"
#include "jni/chat.h"
#include "modules/module.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#ifdef _WIN32
#include <windows.h>
#define getpid GetCurrentProcessId
#else
#include <unistd.h>
#endif
#include <thread>

namespace wraith {
bool debug = false;
}

static std::atomic<bool> initialized{false};
static std::atomic<bool> frame_reported{false};

static void write_status(const char* status) {
    try {
        const char* home_directory = std::getenv(
#ifdef _WIN32
            "USERPROFILE"
#else
            "HOME"
#endif
        );
        std::filesystem::path wraith_directory = std::filesystem::path(home_directory ? home_directory : "/tmp") / ".wraith";
        std::filesystem::create_directories(wraith_directory);
        auto status_path = wraith_directory / ("injection-" + std::to_string(getpid()) + ".status");
        auto temporary_path = status_path.string() + ".tmp";
        {
            std::ofstream status_file(temporary_path);
            status_file << status << '\n';
        }
        #ifdef _WIN32
        MoveFileExW(std::filesystem::path(temporary_path).c_str(), status_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
#else
        std::filesystem::rename(temporary_path, status_path);
#endif
    } catch(...) {
    }
}

extern "C" void wraith_rendered() {
    if(!frame_reported.exchange(true)) {
        write_status("ready");
    }
}

extern "C" void wraith_reset() {
    initialized.store(false);
    frame_reported.store(false);
    write_status("unloaded");
}

extern "C" void wraith_init() {
    bool expected_state = false;

    if(!initialized.compare_exchange_strong(expected_state, true)) {
        return;
    }

    write_status("starting");
    std::thread([]() {
        wraith_log << "[Wraith] Initializing..." << std::endl;
        wraith::ModuleManager::instance().init();
        if(!wraith::ConfigManager::instance().load("default")) {
            wraith::ConfigManager::instance().save("default");
        }

        if(!wraith::gl_hook::install()) {
            wraith_log << "[Wraith] GL hook failed, the GUI won't render" << std::endl;
            wraith_reset();
            write_status("Graphics hook failed to initialize.");

            return;
        }

        wraith::chat::queue("§b[§dWraith§b] §fInjected §8§l| §fPress §dR-Shift§f to open");
        wraith_log << "[Wraith] Ready" << std::endl;
    }).detach();
}

#if !defined(__APPLE__) && !defined(_WIN32)
__attribute__((constructor)) static void on_library_loaded() {
    std::thread([]() {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        wraith_init();
    }).detach();
}

#endif

#ifdef _WIN32
extern "C" __declspec(dllexport) DWORD WINAPI wraith_start(void*) {
    Sleep(1000);
    wraith_init();
    return 0;
}
BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID) {
    if(reason == DLL_PROCESS_ATTACH) {
        HANDLE thread = CreateThread(nullptr, 0, wraith_start, nullptr, 0, nullptr);
        if(thread) CloseHandle(thread);
    }
    return TRUE;
}
#endif
