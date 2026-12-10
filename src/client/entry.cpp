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
#include <unistd.h>
#include <thread>

namespace wraith {
bool debug = false;
}

static std::atomic<bool> initialized{false};
static std::atomic<bool> frame_reported{false};

static void write_status(const char* status) {
    try {
        const char* home_directory = std::getenv("HOME");
        std::filesystem::path wraith_directory = std::filesystem::path(home_directory ? home_directory : "/tmp") / ".wraith";
        std::filesystem::create_directories(wraith_directory);
        auto status_path = wraith_directory / ("injection-" + std::to_string(getpid()) + ".status");
        auto temporary_path = status_path.string() + ".tmp";
        {
            std::ofstream status_file(temporary_path);
            status_file << status << '\n';
        }
        std::filesystem::rename(temporary_path, status_path);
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

#ifndef __APPLE__
__attribute__((constructor)) static void on_library_loaded() {
    std::thread([]() {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        wraith_init();
    }).detach();
}

#endif
