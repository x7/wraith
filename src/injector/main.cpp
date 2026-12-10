#include "gui/injector_gui.h"
#include "platform/platform.h"

#include <cerrno>
#include <climits>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>

namespace fs = std::filesystem;

namespace {
#ifdef _WIN32
constexpr const char* kLibraryName = "wraith-client.dll";
#elif defined(__APPLE__)
constexpr const char* kLibraryName = "libwraith-client.dylib";
#else
constexpr const char* kLibraryName = "libwraith-client.so";
#endif

int read_pid(const char* argument) {
    char* end = nullptr;
    errno = 0;
    long pid = std::strtol(argument, &end, 10);

    if(errno || end == argument || *end || pid <= 0 || pid > INT_MAX) {
        return -1;
    }

    return static_cast<int>(pid);
}

std::string find_library() {
    fs::path executable_folder = fs::path(wraith::platform::executable_path()).parent_path();
    const fs::path candidates[] = {
        executable_folder / kLibraryName,
        executable_folder / ".." / "client" / kLibraryName,
        executable_folder / ".." / ".." / "client" / executable_folder.filename() / kLibraryName,
        executable_folder / ".." / ".." / "src" / "client" / kLibraryName,
    };

    for(const fs::path& candidate : candidates) {
        if(fs::is_regular_file(candidate)) {
            return fs::canonical(candidate).string();
        }
    }

    return "";
}

void print_usage(const char* program) {
    std::cout << "Usage: " << program << " [--pid PID] [path/to/" << kLibraryName << "]\n"
              << "Without --pid, opens the graphical injector.\n";
}
}

bool debug = false;

int main(int argc, char* argv[]) {
    std::string library_path;
    int pid = 0;

    for(int index = 1; index < argc; index++) {
        std::string argument = argv[index];

        if(argument == "--help" || argument == "-h") {
            print_usage(argv[0]);
            return 0;
        }

        if(argument == "--pid" || argument == "-p") {
            if(++index == argc) {
                std::cerr << "Missing PID\n";
                return 1;
            }

            pid = read_pid(argv[index]);

            if(pid < 0) {
                std::cerr << "Invalid PID\n";
                return 1;
            }
        } else if(library_path.empty()) {
            library_path = argument;
        } else {
            std::cerr << "Unexpected argument: " << argument << '\n';
            return 1;
        }
    }

    if(library_path.empty()) {
        library_path = find_library();
    }

    if(library_path.empty() || !fs::is_regular_file(library_path)) {
        std::cerr << "Client library not found\n";
        print_usage(argv[0]);
        return 1;
    }

    library_path = fs::canonical(library_path).string();

    if(pid > 0) {
        bool injected = wraith::platform::inject(pid, library_path);

        if(!injected) {
            std::cerr << wraith::platform::injection_error() << '\n';
        }

        return injected ? 0 : 1;
    }

    wraith::InjectorGui gui;

    if(!gui.init()) {
        std::cerr << "Failed to open injector window\n";
        return 1;
    }

    gui.run(library_path);
    return 0;
}
