#pragma once

#include <string>

namespace wraith::native {
#ifdef __APPLE__
void open_folder(const std::string& path);
#endif
}
