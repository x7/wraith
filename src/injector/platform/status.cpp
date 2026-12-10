#include "platform.h"

#include <cstdlib>
#include <fstream>

namespace wraith::platform {
std::filesystem::path status_path(int pid) {
    const char* home = std::getenv(
#ifdef _WIN32
            "USERPROFILE"
#else
            "HOME"
#endif
        );

    return std::filesystem::path(home ? home : "/tmp") / ".wraith" / ("injection-" + std::to_string(pid) + ".status");
}

std::string read_status(int pid) {
    std::ifstream file(status_path(pid));
    std::string status;
    std::getline(file, status);

    return status;
}

bool status_active(int pid) {
    std::string status = read_status(pid);

    return status == "starting" || status == "ready";
}
}
