#pragma once

#include <string>

namespace wraith::native {
#if defined(__APPLE__) || defined(_WIN32)
void open_folder(const std::string& path);
#endif
}
