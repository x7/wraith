#include "gui/injector_gui.h"
#include "platform/platform.h"

#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>

namespace fs = std::filesystem;

namespace {
constexpr const char* kLibraryName = "libwraith-client.so";
}

bool debug = false;

int main(int argc, char* argv[]) {
    if(!debug) {
        std::freopen("/dev/null", "w", stdout);
        std::freopen("/dev/null", "w", stderr);
    }

    std::string library_path;
    int pid = -1;

    for(int i = 1; i < argc; i++) {
        std::string arg = argv[i];

        if((arg == "--pid" || arg == "-p") && i + 1 < argc) {
            pid = std::atoi(argv[++i]);
            continue;
        }

        if(library_path.empty() && arg.find(".so") != std::string::npos) {
            library_path = arg;
        }
    }

    fs::path exe_folder = fs::canonical("/proc/self/exe").parent_path();
    const fs::path candidates[] = {
        exe_folder / kLibraryName,
        exe_folder / ".." / "client" / kLibraryName,
        exe_folder / ".." / ".." / "src" / "client" / kLibraryName,
    };

    for(const fs::path& candidate : candidates) {
        if(library_path.empty() && fs::exists(candidate)) {
            library_path = fs::canonical(candidate).string();
        }
    }

    if(library_path.empty()) {
        std::cerr << "[Wraith] Client library not found" << std::endl;
        std::cerr << "[Wraith] Usage: " << argv[0] << " [--pid <pid>] [path/to/" << kLibraryName << "]" << std::endl;

        return 1;
    }

    std::cout << "[Wraith] Library: " << library_path << std::endl;

    if(pid > 0) {
        std::cout << "[Wraith] Injecting into PID " << pid << std::endl;
        bool injected = wraith::platform::inject(pid, library_path);
        std::cout << "[Wraith] " << (injected ? "Injection successful" : "Injection failed") << std::endl;

        return injected ? 0 : 1;
    }

    wraith::InjectorGui gui;

    if(!gui.init()) {
        std::cerr << "[Wraith] Failed to initialize GUI" << std::endl;

        return 1;
    }

    gui.run(library_path);

    return 0;
}
