#pragma once

#include <jni.h>
#include <string>

namespace wraith::chat {
void queue(const std::string& message);
void notify(const std::string& message);
bool has_pending();
void flush(JNIEnv* env);
}
