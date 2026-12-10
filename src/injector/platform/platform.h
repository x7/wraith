#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace wraith::platform {
struct McProcess {
    int pid;
    std::string launcher;
    std::string version;
    bool injected = false;
};

std::string executable_path();
std::vector<McProcess> find_minecraft();
bool inject(int pid, const std::string& library_path);
std::string injection_error();
std::filesystem::path status_path(int pid);
std::string read_status(int pid);
bool status_active(int pid);
}
