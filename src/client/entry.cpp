#include "config/config_manager.h"
#include "core/log.h"
#include "hooks/gl_hook.h"
#include "jni/chat.h"
#include "modules/module.h"

#include <atomic>
#include <thread>

namespace wraith {
bool debug = false;
}

static std::atomic<bool> running{false};

extern "C" void wraith_reset() {
    running.store(false);
}

extern "C" void wraith_init() {
    bool expected = false;

    if(!running.compare_exchange_strong(expected, true)) {
        return;
    }

    std::thread([]() {
        wraith_log << "[Wraith] Initializing..." << std::endl;
        wraith::ModuleManager::instance().init();
        if(!wraith::ConfigManager::instance().load("default")) {
            wraith::ConfigManager::instance().save("default");
        }

        if(!wraith::gl_hook::install()) {
            wraith_log << "[Wraith] GL hook failed, the GUI won't render" << std::endl;
            wraith_reset();

            return;
        }

        wraith::chat::queue("§b[§dWraith§b] §fInjected §8§l| §fPress §dR-Shift§f to open");
        wraith_log << "[Wraith] Ready" << std::endl;
    }).detach();
}

__attribute__((constructor)) static void on_library_loaded() {
    wraith_init();
}
