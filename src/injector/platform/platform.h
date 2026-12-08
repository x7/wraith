#pragma once

#include <string>
#include <vector>

namespace wraith::platform {
struct McProcess {
    int pid;
    std::string launcher;
    std::string version;
};

std::vector<McProcess> find_minecraft();
bool inject(int pid, const std::string& library_path);
}
