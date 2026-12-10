#pragma once

#include <string>
#include <vector>

namespace wraith::friends {
bool is_friend(const std::string& name);
bool toggle(const std::string& name);
const std::vector<std::string>& all();
void replace(const std::vector<std::string>& names);
}
