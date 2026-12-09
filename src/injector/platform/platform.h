#pragma once

#include <string>
#include <vector>

namespace wraith::platform {
struct McProcess {
    int pid;
    std::string launcher;
    std::string version;
};

std::string executable_path();
std::vector<McProcess> find_minecraft();
bool inject(int pid, const std::string& library_path);
std::string injection_error();
}
