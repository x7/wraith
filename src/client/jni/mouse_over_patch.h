#pragma once

#include "class_patch.h"

#include <cstdint>
#include <jni.h>
#include <string>
#include <vector>

namespace wraith::mouse_over_patch {
constexpr double kVanillaReach = 3.0;

using class_patch::Instruction;

struct Field {
    const char* name;
    const char* sig;
    double neutral;
    bool (*picks)(const Instruction& ins);
};

struct Wrap {
    const char* method;
    bool (*picks)(const Instruction& ins);
    std::vector<uint8_t> (*tail)(class_patch::ClassWriter& writer, uint16_t helper);
};

struct Part {
    std::vector<Field> fields;
    std::vector<Wrap> wraps;
    std::vector<class_patch::Native> natives;
};

struct RegisterPart {
    explicit RegisterPart(Part part);
};

bool apply(JNIEnv* env);
void set(JNIEnv* env, const char* field, double value);
}
