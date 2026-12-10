#include "inventory.h"
#include "../core/log.h"
#include "class_patch.h"
#include "game.h"
#include "jni_util.h"
#include "player.h"

#include <string>
#include <vector>

namespace wraith::inventory {
namespace {
constexpr int kMaxEnchants = 16;

bool resolved = false;
jfieldID controller_fid = nullptr;
jmethodID click_mid = nullptr;
std::string stack_desc;
std::string open_name;
std::string container_desc;
jclass gui_container = nullptr;
jfieldID gui_slots_fid = nullptr;
jclass container_class = nullptr;
jfieldID open_fid = nullptr;
jfieldID own_fid = nullptr;
jfieldID window_fid = nullptr;
jfieldID slots_fid = nullptr;
jmethodID slot_stack_mid = nullptr;
jmethodID close_mid = nullptr;
jmethodID list_size = nullptr;
jmethodID list_get = nullptr;

bool enchant_resolved = false;
jmethodID ench_list_mid = nullptr;
jmethodID compound_at_mid = nullptr;
jmethodID get_short_mid = nullptr;
jstring id_key = nullptr;
jstring lvl_key = nullptr;

jclass item_entity = nullptr;
jmethodID entity_stack_mid = nullptr;
std::vector<jclass> not_items;

bool name_resolved = false;
jmethodID name_mid = nullptr;

std::string return_type(const std::string& sig) {
    return sig.substr(sig.find(')') + 1);
}

bool game_object(const std::string& desc) {
    return desc.size() > 2 && desc[0] == 'L' && desc.rfind("Ljava/", 0) != 0;
}

jclass type_of(JNIEnv* env, jclass anchor, const std::string& desc) {
    return game_object(desc) ? jni_util::load_class(env, anchor, desc.substr(1, desc.size() - 2)) : nullptr;
}

bool find_method(JNIEnv* env, jclass cls, bool (*shaped)(const std::string& sig, const std::string& want), const std::string& want,
    jni_util::MethodInfo& out) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(jni_util::jvmti(env), cls)) {
        if(!(method.mods & jni_util::kStatic) && shaped(method.sig, want)) {
            out = method;

            return true;
        }
    }

    return false;
}

jmethodID method_where(JNIEnv* env, jclass cls, bool (*shaped)(const std::string& sig, const std::string& want), const std::string& want) {
    jni_util::MethodInfo found{};

    return find_method(env, cls, shaped, want, found) ? found.id : nullptr;
}

bool is_sig(const std::string& sig, const std::string& want) {
    return sig == want;
}

bool click_shaped(const std::string& sig, const std::string&) {
    return sig.rfind("(IIIIL", 0) == 0 && game_object(return_type(sig));
}

bool slot_getter(const std::string& sig, const std::string&) {
    return sig.rfind("(I)L", 0) == 0 && game_object(return_type(sig));
}

jclass container_type(JNIEnv* env, jclass anchor, const std::string& desc) {
    jclass cls = type_of(env, anchor, desc);

    if(cls && method_where(env, cls, slot_getter, "")) {
        return cls;
    }

    jni_util::drop(env, {cls});

    return nullptr;
}

jclass open_read(JNIEnv* env, jclass owner, const std::vector<class_patch::Instruction>& code, class_patch::Instruction& read) {
    for(const class_patch::Instruction& ins : code) {
        jclass cls = ins.op == 0xB4 ? container_type(env, owner, ins.desc) : nullptr;

        if(cls) {
            read = ins;

            return cls;
        }
    }

    return nullptr;
}

void learn_own(JNIEnv* env, jclass anchor, const class_patch::Instruction& read) {
    jclass declaring = jni_util::load_class(env, anchor, read.owner);

    for(const jni_util::FieldInfo& field : declaring ? jni_util::fields_of(jni_util::jvmti(env), declaring) : std::vector<jni_util::FieldInfo>()) {
        own_fid = field.sig == read.desc && field.name != read.name ? field.id : own_fid;
    }

    jni_util::drop(env, {declaring});
}

bool learn_click(JNIEnv* env, jclass cls, jobject player) {
    jni_util::MethodInfo method{};

    if(!find_method(env, cls, click_shaped, "", method)) {
        return false;
    }

    class_patch::Instruction read;
    jclass container = open_read(env, cls, class_patch::live_code(jni_util::jvmti(env), cls, method.id), read);
    jclass player_class = env->GetObjectClass(player);
    open_fid = container ? jni_util::field_id(env, player_class, read.name.c_str(), read.desc.c_str()) : nullptr;
    click_mid = open_fid ? method.id : nullptr;
    stack_desc = return_type(method.sig);
    open_name = read.name;
    container_desc = read.desc;
    container_class = open_fid ? static_cast<jclass>(env->NewGlobalRef(container)) : nullptr;

    if(open_fid) {
        learn_own(env, cls, read);
    }

    jni_util::drop(env, {player_class, container});

    return click_mid != nullptr;
}

bool learn_controller(JNIEnv* env, jclass cls, jobject player) {
    bool found = false;
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        found = learn_click(env, current, player);

        return found;
    });

    return found;
}

bool find_controller(JNIEnv* env, jobject player) {
    jobject mc = Game::instance().minecraft();
    jclass mc_class = mc ? env->GetObjectClass(mc) : nullptr;
    std::vector<jni_util::FieldInfo> fields = mc_class ? jni_util::fields_of(jni_util::jvmti(env), mc_class) : std::vector<jni_util::FieldInfo>();
    jni_util::drop(env, {mc_class});

    for(const jni_util::FieldInfo& field : fields) {
        jobject value = game_object(field.sig) ? env->GetObjectField(mc, field.id) : nullptr;
        jclass cls = value ? env->GetObjectClass(value) : nullptr;
        bool found = cls && learn_controller(env, cls, player);
        jni_util::drop(env, {cls, value});

        if(found) {
            controller_fid = field.id;

            return true;
        }
    }

    return false;
}

std::string window_read(const std::vector<class_patch::Instruction>& code) {
    for(size_t idx = 0; idx + 1 < code.size(); idx++) {
        bool open = code[idx].op == 0xB4 && code[idx].name == open_name;

        if(open && code[idx + 1].op == 0xB4 && code[idx + 1].desc == "I") {
            return code[idx + 1].name;
        }
    }

    return "";
}

bool learn_close_in(JNIEnv* env, jclass cls) {
    jvmtiEnv* jvmti = jni_util::jvmti(env);

    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, cls)) {
        bool candidate = method.sig == "()V" && !(method.mods & (jni_util::kNoBody | jni_util::kStatic));
        std::string window = candidate ? window_read(class_patch::live_code(jvmti, cls, method.id)) : "";

        if(!window.empty()) {
            close_mid = method.id;
            window_fid = jni_util::field_id(env, container_class, window.c_str(), "I");

            return true;
        }
    }

    return false;
}

void learn_close(JNIEnv* env, jobject player) {
    jclass cls = env->GetObjectClass(player);
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        return learn_close_in(env, current);
    });
    env->DeleteLocalRef(cls);

    if(!window_fid) {
        std::vector<jfieldID> ints = jni_util::fields_of_type(env, container_class, "I");
        window_fid = ints.empty() ? nullptr : ints[0];
    }
}

void learn_slots(JNIEnv* env, jobject player) {
    jclass list_class = env->FindClass("java/util/List");
    list_size = env->GetMethodID(list_class, "size", "()I");
    list_get = env->GetMethodID(list_class, "get", "(I)Ljava/lang/Object;");
    jni_util::MethodInfo getter{};
    jclass slot_class = find_method(env, container_class, slot_getter, "", getter) ? type_of(env, container_class, return_type(getter.sig)) : nullptr;
    slot_stack_mid = slot_class ? method_where(env, slot_class, is_sig, "()" + stack_desc) : nullptr;
    jobject own = env->GetObjectField(player, own_fid);

    for(jfieldID field : jni_util::fields_of_type(env, container_class, "Ljava/util/List;")) {
        jobject list = own ? env->GetObjectField(own, field) : nullptr;
        jobject first = list && env->CallIntMethod(list, list_size) > 0 ? env->CallObjectMethod(list, list_get, 0) : nullptr;
        slots_fid = first && slot_class && env->IsInstanceOf(first, slot_class) ? field : slots_fid;
        jni_util::drop(env, {first, list});
    }

    jni_util::drop(env, {own, slot_class, list_class});
}

void resolve(JNIEnv* env, jobject player) {
    resolved = true;
    jni_util::drop(env, {player::hotbar_stack(env, player, 0)});

    if(find_controller(env, player) && own_fid) {
        learn_close(env, player);
        learn_slots(env, player);
    }

    wraith_log << "[Wraith] Inventory clicks: click=" << (click_mid != nullptr) << " own=" << (own_fid != nullptr) << " window=" << (window_fid != nullptr)
               << " slots=" << (slots_fid != nullptr) << " stack=" << (slot_stack_mid != nullptr) << " close=" << (close_mid != nullptr) << std::endl;
}

bool learn_gui_in(JNIEnv* env, jclass cls) {
    for(const jni_util::FieldInfo& field : jni_util::fields_of(jni_util::jvmti(env), cls)) {
        if(field.sig == container_desc) {
            gui_container = static_cast<jclass>(env->NewGlobalRef(cls));
            gui_slots_fid = field.id;

            return true;
        }
    }

    return false;
}

void learn_gui(JNIEnv* env, jobject screen) {
    jclass cls = env->GetObjectClass(screen);
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        return learn_gui_in(env, current);
    });
    env->DeleteLocalRef(cls);
}

std::string enchant_owner(const std::vector<class_patch::Instruction>& code, const std::string& ret) {
    bool named = false;

    for(const class_patch::Instruction& ins : code) {
        named = named || ((ins.op == 0x12 || ins.op == 0x13) && ins.name == "ench");

        if(named && ins.op == 0xB6 && ins.desc == "(Ljava/lang/String;I)" + ret) {
            return ins.owner;
        }
    }

    return "";
}

void adopt_enchants(JNIEnv* env, jclass stack_class, const jni_util::MethodInfo& method, const std::string& compound) {
    std::string ret = return_type(method.sig);
    jclass list_class = type_of(env, stack_class, ret);
    jclass compound_class = jni_util::load_class(env, stack_class, compound);
    compound_at_mid = list_class && compound_class ? method_where(env, list_class, is_sig, "(I)L" + compound + ";") : nullptr;
    get_short_mid = compound_class ? method_where(env, compound_class, is_sig, "(Ljava/lang/String;)S") : nullptr;
    ench_list_mid = compound_at_mid && get_short_mid ? method.id : nullptr;
    jni_util::drop(env, {compound_class, list_class});
}

void resolve_enchants(JNIEnv* env, jobject stack) {
    enchant_resolved = true;
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    jclass stack_class = env->GetObjectClass(stack);

    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, stack_class)) {
        bool candidate = method.sig.rfind("()L", 0) == 0 && !(method.mods & (jni_util::kNoBody | jni_util::kStatic));
        std::string compound = candidate ? enchant_owner(class_patch::live_code(jvmti, stack_class, method.id), return_type(method.sig)) : "";

        if(!compound.empty()) {
            adopt_enchants(env, stack_class, method, compound);
            break;
        }
    }

    jstring id_text = env->NewStringUTF("id");
    jstring lvl_text = env->NewStringUTF("lvl");
    id_key = static_cast<jstring>(env->NewGlobalRef(id_text));
    lvl_key = static_cast<jstring>(env->NewGlobalRef(lvl_text));
    jni_util::drop(env, {lvl_text, id_text, stack_class});
    wraith_log << "[Wraith] Enchant levels: " << (ench_list_mid != nullptr) << std::endl;
}

bool has_text_field(JNIEnv* env, jclass cls) {
    for(const jni_util::FieldInfo& field : jni_util::fields_of(jni_util::jvmti(env), cls)) {
        if(!(field.mods & jni_util::kStatic) && field.sig == "Ljava/lang/String;") {
            return true;
        }
    }

    return false;
}

bool learn_item_entity(JNIEnv* env, jclass cls) {
    jmethodID getter = method_where(env, cls, is_sig, "()" + stack_desc);
    bool found = getter && method_where(env, cls, is_sig, "(" + stack_desc + ")V") && has_text_field(env, cls);

    if(found) {
        item_entity = static_cast<jclass>(env->NewGlobalRef(cls));
        entity_stack_mid = getter;
        wraith_log << "[Wraith] Dropped items: 1" << std::endl;
    }

    return found;
}

bool known_other(JNIEnv* env, jclass cls) {
    for(jclass other : not_items) {
        if(env->IsSameObject(other, cls)) {
            return true;
        }
    }

    return false;
}

void learn_from(JNIEnv* env, jobject entity) {
    jclass cls = env->GetObjectClass(entity);
    bool found = false;

    if(!known_other(env, cls)) {
        jni_util::walk_hierarchy(env, cls, [&](jclass current) {
            found = learn_item_entity(env, current);

            return found;
        });
    }

    if(!found && !known_other(env, cls)) {
        not_items.push_back(static_cast<jclass>(env->NewGlobalRef(cls)));
    }

    env->DeleteLocalRef(cls);
}

bool reads_name(const std::vector<class_patch::Instruction>& code) {
    for(const class_patch::Instruction& ins : code) {
        bool named = (ins.op == 0x12 || ins.op == 0x13) && ins.name == "Name";
        bool checks_tag = ins.op == 0xB6 && ins.desc == "(Ljava/lang/String;I)Z";

        if(named || checks_tag) {
            return true;
        }
    }

    return false;
}

void resolve_name(JNIEnv* env, jobject stack) {
    name_resolved = true;
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    jclass stack_class = env->GetObjectClass(stack);

    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, stack_class)) {
        bool candidate = method.sig == "()Ljava/lang/String;" && !(method.mods & (jni_util::kNoBody | jni_util::kStatic));

        if(candidate && reads_name(class_patch::live_code(jvmti, stack_class, method.id))) {
            name_mid = method.id;
            break;
        }
    }

    env->DeleteLocalRef(stack_class);
    wraith_log << "[Wraith] Item names: " << (name_mid != nullptr) << std::endl;
}
}

bool ready(JNIEnv* env, jobject player) {
    if(!resolved && player) {
        resolve(env, player);
    }

    return click_mid && open_fid && slots_fid && slot_stack_mid && window_fid;
}

jobject screen_container(JNIEnv* env, jobject player, jobject screen) {
    if(!screen || !ready(env, player)) {
        return nullptr;
    }

    if(!gui_container) {
        learn_gui(env, screen);
    }

    bool shown = gui_container && env->IsInstanceOf(screen, gui_container);

    return shown ? env->GetObjectField(screen, gui_slots_fid) : nullptr;
}

bool own_inventory(JNIEnv* env, jobject player, jobject container) {
    jobject own = own_fid ? env->GetObjectField(player, own_fid) : nullptr;
    bool same = own && env->IsSameObject(own, container);
    jni_util::drop(env, {own});

    return same;
}

int slot_count(JNIEnv* env, jobject container) {
    jobject list = container ? env->GetObjectField(container, slots_fid) : nullptr;
    int count = list ? env->CallIntMethod(list, list_size) : 0;
    jni_util::drop(env, {list});

    return jni_util::clear(env) ? 0 : count;
}

jobject slot_stack(JNIEnv* env, jobject container, int slot) {
    jobject list = container ? env->GetObjectField(container, slots_fid) : nullptr;
    jobject holder = list ? env->CallObjectMethod(list, list_get, slot) : nullptr;
    jobject stack = holder && !jni_util::clear(env) ? env->CallObjectMethod(holder, slot_stack_mid) : nullptr;
    jni_util::drop(env, {holder, list});

    return jni_util::clear(env) ? nullptr : stack;
}

bool click(JNIEnv* env, jobject player, jobject container, int slot, int button, Click mode) {
    jobject controller = Game::instance().minecraft() ? env->GetObjectField(Game::instance().minecraft(), controller_fid) : nullptr;

    if(!controller || !container) {
        jni_util::drop(env, {controller});

        return false;
    }

    jint window = env->GetIntField(container, window_fid);
    jobject result = env->CallObjectMethod(controller, click_mid, window, slot, button, static_cast<jint>(mode), player);
    jni_util::drop(env, {result, controller});

    return !jni_util::clear(env);
}

bool close(JNIEnv* env, jobject player) {
    if(!close_mid) {
        return false;
    }

    env->CallVoidMethod(player, close_mid);

    return !jni_util::clear(env);
}

int enchant_level(JNIEnv* env, jobject stack, int id) {
    if(!enchant_resolved && stack) {
        resolve_enchants(env, stack);
    }

    jobject list = stack && ench_list_mid ? env->CallObjectMethod(stack, ench_list_mid) : nullptr;

    for(int idx = 0; list && idx < kMaxEnchants; idx++) {
        jobject tag = env->CallObjectMethod(list, compound_at_mid, idx);
        jshort lvl = tag ? env->CallShortMethod(tag, get_short_mid, lvl_key) : 0;
        jshort found = lvl > 0 ? env->CallShortMethod(tag, get_short_mid, id_key) : -1;
        jni_util::drop(env, {tag});

        if(jni_util::clear(env) || lvl <= 0) {
            break;
        }

        if(found == id) {
            jni_util::drop(env, {list});

            return lvl;
        }
    }

    jni_util::drop(env, {list});
    jni_util::clear(env);

    return 0;
}

jobject dropped_stack(JNIEnv* env, jobject player, jobject entity) {
    if(!entity || !ready(env, player) || player::is_living(env, entity)) {
        return nullptr;
    }

    if(!item_entity) {
        learn_from(env, entity);
    }

    if(!item_entity || !env->IsInstanceOf(entity, item_entity)) {
        return nullptr;
    }

    jobject stack = env->CallObjectMethod(entity, entity_stack_mid);

    return jni_util::clear(env) ? nullptr : stack;
}

std::string display_name(JNIEnv* env, jobject stack) {
    if(!name_resolved && stack) {
        resolve_name(env, stack);
    }

    jobject text = stack && name_mid ? env->CallObjectMethod(stack, name_mid) : nullptr;
    std::string name = !jni_util::clear(env) ? jni_util::to_string(env, text) : "";
    jni_util::drop(env, {text});

    return name;
}
}
