#include "mouse_over_patch.h"
#include "../core/log.h"
#include "class_patch.h"
#include "game.h"
#include "jni_util.h"
#include "mc_mappings.h"

#include <cstring>
#include <string>
#include <vector>

namespace wraith::mouse_over_patch {
namespace {
constexpr jint kNoBody = 0x0008 | 0x0100 | 0x0400;
constexpr const char* kHelperSuffix = "$Reach";

enum class State {
    Unknown,
    Ready,
    Unavailable
};

struct Call {
    std::vector<size_t> pcs;
    std::string owner;
    std::string name;
};

struct Sites {
    std::vector<size_t> reach;
    Call border;
    Call block;
    bool sets_mouse_over = false;
};

State state = State::Unknown;
jvmtiEnv* patcher = nullptr;
jclass renderer = nullptr;
jclass helper = nullptr;
jfieldID reach_fid = nullptr;
jfieldID expand_fid = nullptr;
std::string method_name;
std::string method_sig;
std::string helper_name;
Call border_call;
Call block_call;
size_t reach_patched = 0;
bool border_patched = false;
bool block_patched = false;

uint16_t entry_u2(const unsigned char* pool, const class_patch::ClassInfo& info, uint16_t index, size_t at) {
    return class_patch::read_u2(pool, info.offsets[index] + at);
}

std::string member_part(const unsigned char* pool, const class_patch::ClassInfo& info, uint16_t ref, size_t at) {
    uint16_t name_and_type = entry_u2(pool, info, ref, 3);

    return info.strings[entry_u2(pool, info, name_and_type, at)];
}

std::string member_owner(const unsigned char* pool, const class_patch::ClassInfo& info, uint16_t ref) {
    uint16_t cls = entry_u2(pool, info, ref, 1);

    return info.strings[entry_u2(pool, info, cls, 1)];
}

bool is_vanilla_reach(const unsigned char* pool, const class_patch::ClassInfo& info, uint16_t index) {
    size_t pos = info.offsets[index];

    if(pool[pos] != 6) {
        return false;
    }

    uint64_t bits = static_cast<uint64_t>(class_patch::read_u4(pool, pos + 1)) << 32 | class_patch::read_u4(pool, pos + 5);
    double value = 0.0;
    std::memcpy(&value, &bits, sizeof(value));

    return value == kVanillaReach;
}

bool is_helper_reach(const unsigned char* pool, const class_patch::ClassInfo& info, uint16_t index) {
    std::string owner = member_owner(pool, info, index);
    bool helper_owner = owner.size() > std::strlen(kHelperSuffix) && owner.compare(owner.size() - std::strlen(kHelperSuffix), std::string::npos, kHelperSuffix) == 0;

    return helper_owner && member_part(pool, info, index, 1) == "reach";
}

bool loads_object(unsigned char op) {
    return op == 0x19 || (op >= 0x2A && op <= 0x2D);
}

bool stores_float(unsigned char op) {
    return op == 0x38 || (op >= 0x43 && op <= 0x46);
}

bool writes_mouse_over(const unsigned char* pool, const class_patch::ClassInfo& info, uint16_t index) {
    McNames& names = McNames::instance();

    if(!names.object_mouse_over_field || !names.object_mouse_over_sig) {
        return false;
    }

    return member_part(pool, info, index, 1) == names.object_mouse_over_field && member_part(pool, info, index, 3) == names.object_mouse_over_sig;
}

void note_site(const unsigned char* pool, const class_patch::ClassInfo& info, const unsigned char* code, size_t pc, size_t prev, Sites& sites) {
    unsigned char op = code[pc];

    if(op != 0x14 && op != 0xB2 && op != 0xB5 && op != 0xB6) {
        return;
    }

    uint16_t index = class_patch::read_u2(code, pc + 1);
    bool reach = (op == 0x14 && is_vanilla_reach(pool, info, index)) || (op == 0xB2 && is_helper_reach(pool, info, index));

    if(reach) {
        sites.reach.push_back(pc);
    }

    if(op == 0xB5 && writes_mouse_over(pool, info, index)) {
        sites.sets_mouse_over = true;
    }

    bool float_call = op == 0xB6 && member_part(pool, info, index, 3) == "()F";
    Call* call = nullptr;

    if(float_call && loads_object(code[prev]) && stores_float(code[pc + 3])) {
        call = &sites.border;
    }

    if(float_call && code[pc + 3] == 0x8D) {
        call = &sites.block;
    }

    if(call) {
        call->pcs.push_back(pc);
        call->owner = member_owner(pool, info, index);
        call->name = member_part(pool, info, index, 1);
    }
}

Call single(const Call& call) {
    return call.pcs.size() == 1 ? Call{{}, call.owner, call.name} : Call{};
}

Sites scan(const unsigned char* pool, const class_patch::ClassInfo& info, const unsigned char* code, size_t length) {
    Sites sites;
    size_t prev = 0;

    for(size_t pc = 0; pc < length; pc += class_patch::instruction_length(code, pc)) {
        note_site(pool, info, code, pc, prev, sites);
        prev = pc;
    }

    return sites;
}

Sites sites_of(const unsigned char* pool, const class_patch::ClassInfo& info, const jni_util::MethodInfo& method) {
    unsigned char* code = nullptr;
    jint length = 0;

    if(method.sig != "(F)V" || (method.mods & kNoBody) || patcher->GetBytecodes(method.id, &length, &code) != JVMTI_ERROR_NONE) {
        return {};
    }

    Sites sites = scan(pool, info, code, static_cast<size_t>(length));
    jni_util::jfree(patcher, code);

    return sites;
}

bool has_mouse_over(jclass cls) {
    jint count = 0;
    jint size = 0;
    unsigned char* pool = nullptr;

    if(patcher->GetConstantPool(cls, &count, &size, &pool) != JVMTI_ERROR_NONE) {
        return false;
    }

    class_patch::ClassInfo info;
    class_patch::read_pool(pool, 0, static_cast<uint16_t>(count), info);

    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, cls)) {
        Sites sites = method_name.empty() ? sites_of(pool, info, method) : Sites{};

        if(sites.reach.size() >= 2 && sites.sets_mouse_over) {
            method_name = method.name;
            method_sig = method.sig;
            border_call = single(sites.border);
            block_call = single(sites.block);
        }
    }

    jni_util::jfree(patcher, pool);

    return !method_name.empty();
}

jclass declaring_class(JNIEnv* env, jclass start) {
    jclass cls = static_cast<jclass>(env->NewLocalRef(start));

    while(cls && jni_util::class_name(patcher, cls).rfind("java/", 0) != 0) {
        if(has_mouse_over(cls)) {
            return cls;
        }

        jclass parent = env->GetSuperclass(cls);
        env->DeleteLocalRef(cls);
        cls = parent;
    }

    jni_util::drop(env, {cls});

    return nullptr;
}

bool find_renderer(JNIEnv* env) {
    jobject minecraft = Game::instance().minecraft();
    jclass minecraft_class = env->GetObjectClass(minecraft);

    for(const jni_util::FieldInfo& field : jni_util::fields_of(patcher, minecraft_class)) {
        bool game_object = !renderer && field.sig[0] == 'L' && field.sig.rfind("Ljava/", 0) != 0;
        jobject value = game_object ? env->GetObjectField(minecraft, field.id) : nullptr;
        jclass value_class = value ? env->GetObjectClass(value) : nullptr;
        jclass found = value_class ? declaring_class(env, value_class) : nullptr;

        if(found) {
            renderer = static_cast<jclass>(env->NewGlobalRef(found));
        }

        jni_util::drop(env, {found, value_class, value});
    }

    env->DeleteLocalRef(minecraft_class);

    return renderer != nullptr;
}

std::string wrapper_sig(const Call& call) {
    return "(L" + call.owner + ";)F";
}

std::vector<uint8_t> helper_bytes() {
    class_patch::ClassWriter writer;
    uint16_t this_class = writer.class_ref(helper_name);
    uint16_t super_class = writer.class_ref("java/lang/Object");
    writer.add_field("reach", "D", 0x0009);
    writer.add_field("expand", "F", 0x0009);

    if(!border_call.owner.empty()) {
        uint16_t border = writer.method_ref(writer.class_ref(border_call.owner), border_call.name, "()F");
        uint16_t expand = writer.field_ref(this_class, "expand", "F");
        writer.add_method("border", wrapper_sig(border_call), 2, 1, {
            0x2A,
            0xB6, static_cast<uint8_t>(border >> 8), static_cast<uint8_t>(border),
            0xB2, static_cast<uint8_t>(expand >> 8), static_cast<uint8_t>(expand),
            0x62,
            0xAE,
        }, 0x0009);
    }

    if(!block_call.owner.empty()) {
        uint16_t block = writer.method_ref(writer.class_ref(block_call.owner), block_call.name, "()F");
        uint16_t reach = writer.field_ref(this_class, "reach", "D");
        uint16_t max = writer.method_ref(writer.class_ref("java/lang/Math"), "max", "(FF)F");
        writer.add_method("block", wrapper_sig(block_call), 3, 1, {
            0x2A,
            0xB6, static_cast<uint8_t>(block >> 8), static_cast<uint8_t>(block),
            0xB2, static_cast<uint8_t>(reach >> 8), static_cast<uint8_t>(reach),
            0x90,
            0xB8, static_cast<uint8_t>(max >> 8), static_cast<uint8_t>(max),
            0xAE,
        }, 0x0009);
    }

    return writer.finish(this_class, super_class);
}

bool define_helper(JNIEnv* env) {
    helper_name = jni_util::class_name(patcher, renderer) + kHelperSuffix;
    jclass cls = jni_util::load_class(env, renderer, helper_name);

    if(!cls) {
        std::vector<uint8_t> bytes = helper_bytes();
        jobject loader = jni_util::class_loader(env, renderer);
        cls = env->DefineClass(helper_name.c_str(), loader, reinterpret_cast<const jbyte*>(bytes.data()), static_cast<jsize>(bytes.size()));
        cls = jni_util::clear(env) ? nullptr : cls;
        jni_util::drop(env, {loader});
    }

    reach_fid = cls ? env->GetStaticFieldID(cls, "reach", "D") : nullptr;
    expand_fid = cls ? env->GetStaticFieldID(cls, "expand", "F") : nullptr;
    jni_util::clear(env);

    if(reach_fid && expand_fid) {
        helper = static_cast<jclass>(env->NewGlobalRef(cls));
        env->SetStaticDoubleField(helper, reach_fid, kVanillaReach);
        env->SetStaticFloatField(helper, expand_fid, 0.0f);
    }

    jni_util::drop(env, {cls});

    return helper != nullptr;
}

void put_instruction(std::vector<unsigned char>& bytes, size_t pos, unsigned char op, uint16_t index) {
    bytes[pos] = op;
    bytes[pos + 1] = static_cast<unsigned char>(index >> 8);
    bytes[pos + 2] = static_cast<unsigned char>(index);
}

struct Wrap {
    size_t pc = 0;
    uint16_t ref = 0;
};

Wrap wrap_call(class_patch::ClassWriter& pool, uint16_t helper_ref, const char* method, const Call& wanted, const Call& found) {
    if(wanted.owner.empty() || found.pcs.size() != 1) {
        return {};
    }

    return {found.pcs[0], pool.method_ref(helper_ref, method, wrapper_sig(wanted))};
}

std::vector<unsigned char> patch_renderer(const unsigned char* data, size_t length) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, method_name, method_sig, info);

    if(!code_pos) {
        return {};
    }

    Sites sites = scan(data, info, data + code_pos + 14, class_patch::read_u4(data, code_pos + 10));

    if(sites.reach.size() < 2) {
        return {};
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t helper_ref = pool.class_ref(helper_name);
    uint16_t reach_ref = pool.field_ref(helper_ref, "reach", "D");
    Wrap border = wrap_call(pool, helper_ref, "border", border_call, sites.border);
    Wrap block = wrap_call(pool, helper_ref, "block", block_call, sites.block);
    std::vector<unsigned char> result = pool.extend(data, length, info);
    size_t code_start = code_pos + 14 + pool.pool_size();

    for(size_t pc : sites.reach) {
        put_instruction(result, code_start + pc, 0xB2, reach_ref);
    }

    for(const Wrap& wrap : {border, block}) {
        if(wrap.ref) {
            put_instruction(result, code_start + wrap.pc, 0xB8, wrap.ref);
        }
    }

    border_patched = border.ref != 0;
    block_patched = block.ref != 0;

    reach_patched = sites.reach.size();

    return result;
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(!redefined || !env->IsSameObject(redefined, renderer)) {
        return;
    }

    class_patch::hand_back(jvmti, patch_renderer(data, static_cast<size_t>(length)), new_length, new_data);
}
}

bool apply(JNIEnv* env) {
    if(state != State::Unknown) {
        return state == State::Ready;
    }

    state = State::Unavailable;
    patcher = class_patch::create(env, on_class_file);

    if(!patcher || !Game::instance().minecraft() || !find_renderer(env) || !define_helper(env)) {
        wraith_log << "[Wraith] Reach: crosshair code not found" << std::endl;

        return false;
    }

    bool ok = class_patch::retransform(env, patcher, renderer) && reach_patched >= 2;
    state = ok ? State::Ready : State::Unavailable;
    wraith_log << "[Wraith] Reach: patched " << helper_name << " reach=" << reach_patched << " hitboxes=" << border_patched
               << " block=" << block_patched << " ok=" << ok << std::endl;

    return ok;
}

void set_reach(JNIEnv* env, double reach) {
    if(state == State::Ready) {
        env->SetStaticDoubleField(helper, reach_fid, reach);
    }
}

void set_expand(JNIEnv* env, float expand) {
    if(state == State::Ready && border_patched) {
        env->SetStaticFloatField(helper, expand_fid, expand);
    }
}
}
