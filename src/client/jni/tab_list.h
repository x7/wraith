#pragma once

#include <jni.h>
#include <string>
#include <unordered_map>

namespace wraith::tab_list {
using Entries = std::unordered_map<std::string, int>;

bool entries(JNIEnv* env, Entries& out);
std::string strip_codes(const std::string& text);
}
