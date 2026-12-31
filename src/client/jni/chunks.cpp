#include "chunks.h"
#include "../core/log.h"
#include "class_patch.h"
#include "jni_util.h"
#include "player.h"

#include <algorithm>
#include <string>

namespace wraith::chunks {
namespace {
constexpr size_t kLegacyNibbleArrays = 4;
constexpr size_t kLegacyMetaSlot = 1;

bool learned = false;
jvmtiEnv* jvmti = nullptr;
jfieldID sections_fid = nullptr;
jfieldID data_fid = nullptr;
jfieldID meta_fid = nullptr;
jfieldID nibble_fid = nullptr;
jmethodID get_chunk = nullptr;
bool wide = false;

jfieldID byte_array_of(JNIEnv* env, jclass owner, const std::string& sig) {
    if(sig.rfind("L", 0) != 0 || sig.rfind("Ljava/", 0) == 0) {
        return nullptr;
    }

    jclass cls = jni_util::load_class(env, owner, sig.substr(1, sig.size() - 2));
    std::vector<jfieldID> bytes = cls ? jni_util::fields_of_type(env, cls, "[B") : std::vector<jfieldID>{};
    jni_util::drop(env, {cls});

    return bytes.size() == 1 ? bytes[0] : nullptr;
}

void learn_legacy_meta(JNIEnv* env, jclass cls) {
    std::vector<jfieldID> nibble_arrays;

    for(const jni_util::FieldInfo& field : jni_util::fields_of(jvmti, cls)) {
        jfieldID bytes = byte_array_of(env, cls, field.sig);

        if(bytes) {
            nibble_fid = bytes;
            nibble_arrays.push_back(field.id);
        }
    }

    meta_fid = nibble_arrays.size() == kLegacyNibbleArrays ? nibble_arrays[kLegacyMetaSlot] : nullptr;
}

bool learn_section(JNIEnv* env, jclass cls) {
    int ints = 0;
    std::vector<jni_util::FieldInfo> arrays;

    for(const jni_util::FieldInfo& field : jni_util::fields_of(jvmti, cls)) {
        ints += field.sig == "I" ? 1 : 0;

        if(field.sig == "[C" || field.sig == "[B") {
            arrays.push_back(field);
        }
    }

    if(ints < 3 || arrays.size() != 1) {
        return false;
    }

    data_fid = arrays[0].id;
    wide = arrays[0].sig == "[C";

    if(!wide) {
        learn_legacy_meta(env, cls);
    }

    return true;
}

bool learn_chunk(JNIEnv* env, jclass cls) {
    for(const jni_util::FieldInfo& field : jni_util::fields_of(jvmti, cls)) {
        if(field.sig.rfind("[L", 0) != 0) {
            continue;
        }

        jclass element = jni_util::load_class(env, cls, field.sig.substr(2, field.sig.size() - 3));
        bool found = element && learn_section(env, element);
        jni_util::drop(env, {element});

        if(found) {
            sections_fid = field.id;

            return true;
        }
    }

    return false;
}

bool shifts(const std::vector<class_patch::Instruction>& code) {
    return std::any_of(code.begin(), code.end(), [](const class_patch::Instruction& ins) {
        return ins.op == 0x7A;
    });
}

bool chunk_getter(JNIEnv* env, jclass cls, const jni_util::MethodInfo& method) {
    bool shaped = method.sig.rfind("(II)L", 0) == 0 && !(method.mods & jni_util::kNoBody);

    if(!shaped || shifts(class_patch::live_code(jvmti, cls, method.id))) {
        return false;
    }

    jclass chunk = jni_util::load_class(env, cls, method.sig.substr(5, method.sig.size() - 6));
    bool found = chunk && learn_chunk(env, chunk);
    jni_util::drop(env, {chunk});
    get_chunk = found ? method.id : nullptr;

    return found;
}

bool world_class(JNIEnv* env, jclass start) {
    bool found = false;
    jni_util::walk_hierarchy(env, start, [&](jclass cls) {
        for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, cls)) {
            found = found || chunk_getter(env, cls, method);
        }

        return found;
    });

    return found;
}

void read_legacy_meta(JNIEnv* env, jobject section, Section& blocks) {
    jobject nibbles = meta_fid ? env->GetObjectField(section, meta_fid) : nullptr;
    auto bytes = nibbles ? static_cast<jbyteArray>(env->GetObjectField(nibbles, nibble_fid)) : nullptr;

    if(!bytes) {
        jni_util::drop(env, {nibbles});

        return;
    }

    jsize len = std::min(env->GetArrayLength(bytes), static_cast<jsize>(kSectionSize / 2));
    auto raw = static_cast<const uint8_t*>(env->GetPrimitiveArrayCritical(bytes, nullptr));

    for(jsize idx = 0; idx < len * 2; idx++) {
        blocks[idx] |= (raw[idx >> 1] >> ((idx & 1) * 4)) & 15;
    }

    env->ReleasePrimitiveArrayCritical(bytes, const_cast<uint8_t*>(raw), JNI_ABORT);
    jni_util::drop(env, {bytes, nibbles});
}

void read_section(JNIEnv* env, jobject section, Section& blocks) {
    jarray data = static_cast<jarray>(env->GetObjectField(section, data_fid));

    if(!data) {
        return;
    }

    blocks.assign(kSectionSize, 0);
    jsize len = std::min(env->GetArrayLength(data), static_cast<jsize>(kSectionSize));
    void* raw = env->GetPrimitiveArrayCritical(data, nullptr);

    for(jsize idx = 0; idx < len; idx++) {
        blocks[idx] = wide ? static_cast<const jchar*>(raw)[idx] : static_cast<uint16_t>(static_cast<const uint8_t*>(raw)[idx] << 4);
    }

    env->ReleasePrimitiveArrayCritical(data, raw, JNI_ABORT);
    env->DeleteLocalRef(data);

    if(!wide) {
        read_legacy_meta(env, section, blocks);
    }
}
}

bool ready(JNIEnv* env) {
    if(learned) {
        return get_chunk != nullptr;
    }

    jobject world = player::world(env);

    if(!world) {
        return false;
    }

    learned = true;
    jvmti = jni_util::jvmti(env);
    jclass cls = env->GetObjectClass(world);
    bool found = world_class(env, cls);
    jni_util::drop(env, {cls, world});
    wraith_log << "[Wraith] Chunks: found=" << found << " wide=" << wide << " legacy_meta=" << (meta_fid != nullptr) << std::endl;

    return found;
}

bool read(JNIEnv* env, jobject world, int chunk_x, int chunk_z, Column& column) {
    jobject chunk = env->CallObjectMethod(world, get_chunk, chunk_x, chunk_z);
    chunk = jni_util::clear(env) ? nullptr : chunk;
    auto sections = chunk ? static_cast<jobjectArray>(env->GetObjectField(chunk, sections_fid)) : nullptr;
    jsize count = sections ? std::min(env->GetArrayLength(sections), static_cast<jsize>(kSections)) : 0;
    bool loaded = chunk != nullptr;

    for(Section& section : column) {
        section.clear();
    }

    for(jsize i = 0; i < count; i++) {
        jobject section = env->GetObjectArrayElement(sections, i);

        if(section) {
            read_section(env, section, column[i]);
        }

        jni_util::drop(env, {section});
    }

    jni_util::drop(env, {sections, chunk});

    return loaded;
}

uint16_t block_at(JNIEnv* env, jobject world, ColumnCache& cache, int x, int y, int z) {
    if(y < 0 || y >= kWorldHeight) {
        return 0;
    }

    std::pair<int, int> key = {x >> 4, z >> 4};
    auto it = cache.find(key);

    if(it == cache.end()) {
        it = cache.emplace(key, Column{}).first;
        read(env, world, key.first, key.second, it->second);
    }

    const Section& section = it->second[y >> 4];

    return section.empty() ? 0 : section[block_index(x, y, z)];
}
}
