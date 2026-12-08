#pragma once

#include <initializer_list>
#include <vector>

namespace wraith::gl_util {
std::vector<void*> loaded_libraries(std::initializer_list<const char*> names, std::initializer_list<const char*> path_keywords);
void* resolve(const char* name);
}
