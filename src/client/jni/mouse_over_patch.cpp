#include "mouse_over_patch.h"
#include "../core/log.h"
#include "game.h"
#include "jni_util.h"
#include "mc_mappings.h"

#include <map>

namespace wraith::mouse_over_patch {
namespace {

enum class State {
    Unknown,
    Ready,
    Unavailable
};

struct Found {
    std::string owner;
    std::string name;
    std::string desc;
};

constexpr uint16_t kTailStack = 6;

struct Loads {
    std::vector<uint8_t> code;
    uint16_t slots = 1;
};

struct Swap {
    size_t pc;
    unsigned char op;
    uint16_t ref;
};

std::vector<Part>& parts() {
    static std::vector<Part> registered;

    return registered;
}

State state = State::Unknown;
jvmtiEnv* patcher = nullptr;
jclass renderer = nullptr;
jclass helper = nullptr;
std::string method_name;
std::string method_sig;
std::string helper_name;
std::map<std::string, Found> found_calls;
std::map<std::string, std::pair<jfieldID, std::string>> helper_fields;
int swapped = 0;

bool is_mouse_over(const std::vector<Instruction>& list) {
    McNames& names = McNames::instance();
    int reach = 0;
    bool writes = false;

    if(!names.object_mouse_over_field || !names.object_mouse_over_sig) {
        return false;
    }

    for(const Instruction& ins : list) {
        reach += (ins.op == 0x14 && ins.number == kVanillaReach) || (ins.op == 0xB2 && ins.name == "reach" && ins.desc == "D") ? 1 : 0;
        writes = writes || (ins.op == 0xB5 && ins.name == names.object_mouse_over_field && ins.desc == names.object_mouse_over_sig);
    }

    return reach >= 2 && writes;
}

const Instruction* single_pick(const std::vector<Instruction>& list, bool (*picks)(const Instruction&)) {
    const Instruction* picked = nullptr;
    int count = 0;

    for(const Instruction& ins : list) {
        if(picks(ins)) {
            picked = &ins;
            count++;
        }
    }

    return count == 1 ? picked : nullptr;
}

void remember_calls(const std::vector<Instruction>& list) {
    for(const Part& part : parts()) {
        for(const Wrap& wrap : part.wraps) {
            const Instruction* call = single_pick(list, wrap.picks);
            found_calls[wrap.method] = call ? Found{call->owner, call->name, call->desc} : Found{};
        }
    }
}

bool find_renderer(JNIEnv* env) {
    class_patch::FoundMethod found = class_patch::find_minecraft_method(env, patcher, "(F)V", is_mouse_over);

    if(!found.cls) {
        return false;
    }

    renderer = static_cast<jclass>(env->NewGlobalRef(found.cls));
    method_name = found.name;
    method_sig = found.sig;
    remember_calls(found.code);
    env->DeleteLocalRef(found.cls);

    return true;
}

std::string params_of(const std::string& desc) {
    return desc.substr(1, desc.find(')') - 1);
}

std::string return_of(const std::string& desc) {
    return desc.substr(desc.find(')') + 1);
}

std::string wrapper_sig(const Found& call) {
    return "(L" + call.owner + ";" + params_of(call.desc) + ")" + return_of(call.desc);
}

uint8_t typed_op(char type, uint8_t int_op) {
    size_t wide = std::string("JFD").find(type);

    if(type == 'L' || type == '[') {
        return int_op + 4;
    }

    return wide == std::string::npos ? int_op : static_cast<uint8_t>(int_op + wide + 1);
}

size_t next_type(const std::string& params, size_t pos) {
    while(params[pos] == '[') {
        pos++;
    }

    return params[pos] == 'L' ? params.find(';', pos) + 1 : pos + 1;
}

Loads load_params(const std::string& params) {
    Loads loads;

    for(size_t pos = 0; pos < params.size(); pos = next_type(params, pos)) {
        char type = params[pos];
        loads.code.push_back(typed_op(type, 0x15));
        loads.code.push_back(static_cast<uint8_t>(loads.slots));
        loads.slots += type == 'D' || type == 'J' ? 2 : 1;
    }

    return loads;
}

void add_wrapper(class_patch::ClassWriter& writer, uint16_t this_class, const Wrap& wrap) {
    const Found& call = found_calls[wrap.method];

    if(call.owner.empty()) {
        return;
    }

    std::string ret = return_of(call.desc);
    Loads loads = load_params(params_of(call.desc));
    uint16_t target = writer.method_ref(writer.class_ref(call.owner), call.name, call.desc);
    std::vector<uint8_t> code = {0x2A};
    code.insert(code.end(), loads.code.begin(), loads.code.end());
    code.insert(code.end(), {0xB6, static_cast<uint8_t>(target >> 8), static_cast<uint8_t>(target)});
    std::vector<uint8_t> tail = wrap.tail(writer, this_class);
    code.insert(code.end(), tail.begin(), tail.end());
    code.push_back(ret == "V" ? 0xB1 : typed_op(ret[0], 0xAC));
    writer.add_method(wrap.method, wrapper_sig(call), loads.slots + kTailStack, loads.slots, code, 0x0009);
}

std::vector<uint8_t> helper_bytes() {
    class_patch::ClassWriter writer;
    uint16_t this_class = writer.class_ref(helper_name);
    uint16_t super_class = writer.class_ref("java/lang/Object");

    for(const Part& part : parts()) {
        for(const Field& field : part.fields) {
            writer.add_field(field.name, field.sig, 0x0009);
        }

        for(const Wrap& wrap : part.wraps) {
            add_wrapper(writer, this_class, wrap);
        }

        for(const class_patch::Native& native : part.natives) {
            writer.add_native(native.name, native.sig);
        }
    }

    return writer.finish(this_class, super_class);
}

void store_field(JNIEnv* env, const Field& field) {
    jfieldID fid = env->GetStaticFieldID(helper, field.name, field.sig);

    if(jni_util::clear(env) || !fid) {
        return;
    }

    helper_fields[field.name] = {fid, field.sig};
    set(env, field.name, field.neutral);
}

bool define_helper(JNIEnv* env) {
    helper_name = jni_util::class_name(patcher, renderer) + "$Reach";
    helper = class_patch::define_class(env, renderer, helper_name, helper_bytes());

    if(!helper) {
        return false;
    }

    std::vector<JNINativeMethod> natives;

    for(const Part& part : parts()) {
        for(const Field& field : part.fields) {
            store_field(env, field);
        }

        for(const class_patch::Native& native : part.natives) {
            natives.push_back({const_cast<char*>(native.name), const_cast<char*>(native.sig), native.fn});
        }
    }

    bool bound = natives.empty() || env->RegisterNatives(helper, natives.data(), static_cast<jint>(natives.size())) == JNI_OK;

    return !jni_util::clear(env) && bound;
}

void swap_reads(const std::vector<Instruction>& list, const Field& field, uint16_t ref, std::vector<Swap>& swaps) {
    for(const Instruction& ins : list) {
        if(field.picks(ins)) {
            swaps.push_back({ins.pc, 0xB2, ref});
        }
    }
}

void plan_part(const Part& part, const std::vector<Instruction>& list, class_patch::ClassWriter& pool, uint16_t helper_ref, std::vector<Swap>& swaps) {
    for(const Field& field : part.fields) {
        if(field.picks) {
            swap_reads(list, field, pool.field_ref(helper_ref, field.name, field.sig), swaps);
        }
    }

    for(const Wrap& wrap : part.wraps) {
        const Found& call = found_calls[wrap.method];
        const Instruction* ins = call.owner.empty() ? nullptr : single_pick(list, wrap.picks);

        if(ins) {
            swaps.push_back({ins->pc, 0xB8, pool.method_ref(helper_ref, wrap.method, wrapper_sig(call))});
        }
    }
}

std::vector<unsigned char> patch_renderer(const unsigned char* data, size_t length) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, method_name, method_sig, info);

    if(!code_pos) {
        return {};
    }

    std::vector<Instruction> list = class_patch::decode_method(data, info, code_pos);
    class_patch::ClassWriter pool(info.pool_count);
    uint16_t helper_ref = pool.class_ref(helper_name);
    std::vector<Swap> swaps;

    for(const Part& part : parts()) {
        plan_part(part, list, pool, helper_ref, swaps);
    }

    std::vector<unsigned char> result = pool.extend(data, length, info);
    size_t code_start = code_pos + 14 + pool.pool_size();

    for(const Swap& swap : swaps) {
        class_patch::put_instruction(result, code_start + swap.pc, swap.op, swap.ref);
    }

    swapped = static_cast<int>(swaps.size());

    return swaps.empty() ? std::vector<unsigned char>() : result;
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(!redefined || !helper || !env->IsSameObject(redefined, renderer)) {
        return;
    }

    class_patch::hand_back(jvmti, patch_renderer(data, static_cast<size_t>(length)), new_length, new_data);
}
}

RegisterPart::RegisterPart(Part part) {
    parts().push_back(part);
}

bool apply(JNIEnv* env) {
    if(state != State::Unknown) {
        return state == State::Ready;
    }

    state = State::Unavailable;
    patcher = class_patch::create(env, on_class_file);

    if(!patcher || !Game::instance().minecraft() || !find_renderer(env) || !define_helper(env)) {
        wraith_log << "[Wraith] Crosshair patch: getMouseOver not found" << std::endl;

        return false;
    }

    bool ok = class_patch::retransform(env, patcher, renderer) && swapped > 0;
    state = ok ? State::Ready : State::Unavailable;
    wraith_log << "[Wraith] Crosshair patch: " << helper_name << " swapped=" << swapped << " ok=" << ok << std::endl;

    return ok;
}

void set(JNIEnv* env, const char* field, double value) {
    auto it = helper_fields.find(field);

    if(!helper || it == helper_fields.end()) {
        return;
    }

    if(it->second.second == "D") {
        env->SetStaticDoubleField(helper, it->second.first, value);

        return;
    }

    env->SetStaticFloatField(helper, it->second.first, static_cast<float>(value));
}
}
