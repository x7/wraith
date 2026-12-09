#include "mc_mappings.h"
#include "../core/log.h"

#include <algorithm>
#include <cstring>
#include <map>

namespace wraith {
namespace ju = jni_util;

namespace {
constexpr jint kPrivate = 0x0002;
constexpr jint kFinal = 0x0010;
constexpr jint kNative = 0x0100;
constexpr jint kAbstract = 0x0400;

const Names kGetMinecraft = {
    .mcp = "getMinecraft",
    .srg = "func_71410_x",
    .oneclient = "m_20213497",
    .cheatbreaker_1_7_10 = "IllllIIIIIlIlllllllllIIlI",
    .cheatbreaker_1_8_9 = "IlIIIlllIIIIIlIlllIIIIlII",
    .vanilla_1_7_10 = "B",
    .vanilla_1_8_9 = "A",
};

const Names kTheMinecraft = {
    .mcp = "theMinecraft",
    .srg = "field_71432_P",
    .oneclient = "f_33079084",
    .cheatbreaker_1_7_10 = "IllIIllllIIIIllllIlllllIl",
    .cheatbreaker_1_8_9 = "IlIIIIIlIlllllllIIlIlIIll",
    .vanilla_1_7_10 = "M",
    .vanilla_1_8_9 = "S",
};

const Names kPlayer = {
    .mcp = "thePlayer",
    .srg = "field_71439_g",
    .oneclient = "f_28396371",
    .cheatbreaker_1_7_10 = "IllIIIIIlIllIIlIIlIlllIll",
    .cheatbreaker_1_8_9 = "IlllIIIIllIlIllIIIlIlllll",
    .vanilla_1_7_10 = "h",
    .vanilla_1_8_9 = "h",
};

const Names kGameSettings = {
    .mcp = "gameSettings",
    .srg = "field_71474_y",
    .oneclient = "f_58088711",
    .cheatbreaker_1_7_10 = "IlllllIIllIlIIllIlIllIlII",
    .cheatbreaker_1_8_9 = "IlIIIlIIlIlIlIIIllIIIlIII",
    .vanilla_1_7_10 = "u",
    .vanilla_1_8_9 = "t",
};

const Names kCurrentScreen = {
    .mcp = "currentScreen",
    .srg = "field_71462_r",
    .oneclient = "f_70816363",
    .cheatbreaker_1_7_10 = "IllIlllllIIlllIlllllIlIIl",
    .cheatbreaker_1_8_9 = "IlIllIllIIIlllIIIIlllllII",
    .vanilla_1_7_10 = "n",
    .vanilla_1_8_9 = "m",
};

const Names kInGameFocus = {
    .mcp = "inGameHasFocus",
    .srg = "field_71415_G",
    .oneclient = "f_92501186",
    .cheatbreaker_1_7_10 = "IlIIIlIIlIlIllllIlIllllIl",
    .cheatbreaker_1_8_9 = "IlIlIllIIlIllIIllIlIIIlIl",
    .vanilla_1_7_10 = "x",
    .vanilla_1_8_9 = "w",
};

const Names kDisplayScreen = {
    .mcp = "displayGuiScreen",
    .srg = "func_147108_a",
    .cheatbreaker_1_7_10 = "IllIIIlIIlIIlIlIIlllIIllI",
    .cheatbreaker_1_8_9 = "IllIIIllIIlIIIIIllllIIlII",
    .vanilla_1_7_10 = "a",
    .vanilla_1_8_9 = "a",
};

const Names kDrawScreen = {
    .mcp = "drawScreen",
    .srg = "func_73863_a",
    .cheatbreaker_1_7_10 = "IllIIIlIIlIIlIlIIlllIIllI",
    .cheatbreaker_1_8_9 = "IllIIIllIIlIIIIIllllIIlII",
    .vanilla_1_7_10 = "a",
    .vanilla_1_8_9 = "a",
};

const Names kPauseGame = {
    .mcp = "doesGuiPauseGame",
    .srg = "func_73868_f",
    .cheatbreaker_1_7_10 = "IlIIllIIllIlIIIllllIIllIl",
    .cheatbreaker_1_8_9 = "IllllllIlllllllIIlIIIIIII",
    .vanilla_1_7_10 = "d",
    .vanilla_1_8_9 = "d",
};

const Names kHandleKeyboard = {
    .mcp = "handleKeyboardInput",
    .srg = "func_146282_l",
    .cheatbreaker_1_7_10 = "IlllIlIllIlIlIlllIIlIlIlI",
    .cheatbreaker_1_8_9 = "IlIIlIlIllllIIIIIllIIIllI",
    .vanilla_1_7_10 = "l",
    .vanilla_1_8_9 = "l",
};

const Names kHandleInput = {
    .mcp = "handleInput",
    .srg = "func_146269_k",
    .cheatbreaker_1_7_10 = "IlIllIIllllIlIllIIlIIllll",
    .cheatbreaker_1_8_9 = "IlIIllllIlIlIIlIlllIIllII",
    .vanilla_1_7_10 = "p",
    .vanilla_1_8_9 = "p",
};

const Names kHandleMouse = {
    .mcp = "handleMouseInput",
    .srg = "func_146274_d",
    .cheatbreaker_1_7_10 = "IlIlIIIIIlIIlIlllIlIIIIlI",
    .cheatbreaker_1_8_9 = "IlIlIlIIlIIIlllIlllllIlII",
    .vanilla_1_7_10 = "k",
    .vanilla_1_8_9 = "k",
};

const Names kKeybindDescription = {
    .mcp = "keyDescription",
    .srg = "field_74515_c",
    .oneclient = "f_54130288",
    .cheatbreaker_1_7_10 = "IlIlIIlIlIlIlIlIlIIIIlIIl",
    .cheatbreaker_1_8_9 = "IlllIIIlIIIlIlIIlIIIlIllI",
    .vanilla_1_7_10 = "d",
    .vanilla_1_8_9 = "d",
};

const Names kKeybindPressed = {
    .mcp = "pressed",
    .srg = "field_74513_e",
    .oneclient = "f_12238520",
    .cheatbreaker_1_7_10 = "IllIIIlIIlIIlIlIIlllIIllI",
    .cheatbreaker_1_8_9 = "IlIlIlIIlIIIlllIlllllIlII",
    .vanilla_1_7_10 = "h",
    .vanilla_1_8_9 = "h",
};

const Names kSetKeyState = {
    .mcp = "setKeyBindState",
    .srg = "func_74510_a",
    .oneclient = "m_57566831",
    .cheatbreaker_1_7_10 = "IllIIIlIIlIIlIlIIlllIIllI",
    .cheatbreaker_1_8_9 = "IllIIIllIIlIIIIIllllIIlII",
    .vanilla_1_7_10 = "a",
    .vanilla_1_8_9 = "a",
};

const Names kUnpressAllKeys = {
    .mcp = "unPressAllKeys",
    .srg = "func_74506_a",
    .cheatbreaker_1_7_10 = "IlIIllIIllIlIIIllllIIllIl",
    .cheatbreaker_1_8_9 = "IlllIlIIIlIIIlllIIllIIlIl",
    .vanilla_1_7_10 = "a",
    .vanilla_1_8_9 = "a",
};

const Names kMoveForward = {
    .mcp = "moveForward",
    .srg = "field_70701_bs",
    .oneclient = "f_21699669",
    .cheatbreaker_1_7_10 = "IllllIlIIlIIIlllIIlIIllII",
    .cheatbreaker_1_8_9 = "IlIllIIIIllIllIIIIIlIlIll",
    .vanilla_1_7_10 = "be",
    .vanilla_1_8_9 = "ba",
};

const Names kInputForward = {
    .mcp = "moveForward",
    .srg = "field_78900_b",
    .oneclient = "f_81168741",
    .cheatbreaker_1_7_10 = "IllIIllllIIIIllllIlllllIl",
    .cheatbreaker_1_8_9 = "IlIlIIIIllIIIIIlIlIllIllI",
};

const Names kInputStrafe = {
    .mcp = "moveStrafe",
    .srg = "field_78902_a",
    .oneclient = "f_54482307",
    .cheatbreaker_1_7_10 = "IlIIlllIIllIlIIIlIIIlIIlI",
    .cheatbreaker_1_8_9 = "IlIIlIIlIIIIIllllIIIIIIII",
};

const Names kKeybindCode = {
    .mcp = "keyCode",
    .srg = "field_74512_d",
    .oneclient = "f_57264828",
    .cheatbreaker_1_7_10 = "IlIlIIIlIllllIlIlIIlIIlIl",
    .cheatbreaker_1_8_9 = "IllIIIIIlIlIIllIIllIllIIl",
    .laby_1_7_10 = "field_1664",
    .vanilla_1_7_10 = "g",
    .vanilla_1_8_9 = "g",
};

const Names kPressTime = {
    .mcp = "pressTime",
    .srg = "field_151474_i",
    .oneclient = "f_40334952",
    .cheatbreaker_1_7_10 = "IlIlIIIIIlIIlIlllIlIIIIlI",
    .cheatbreaker_1_8_9 = "IlIlllIlIlIllllIIlIIIllIl",
    .laby_1_7_10 = "field_1662",
    .vanilla_1_7_10 = "i",
    .vanilla_1_8_9 = "i",
};

const Names kOnTick = {
    .mcp = "onTick",
    .srg = "func_74507_a",
    .oneclient = "m_48437315",
    .cheatbreaker_1_7_10 = "IlIIIIIllllIllIIIlIllIIII",
    .cheatbreaker_1_8_9 = "IlIIlllllllllIlIlIlIIIlII",
    .laby_1_7_10 = "method_1427",
    .vanilla_1_7_10 = "a",
    .vanilla_1_8_9 = "a",
};

const Names kLeftClickCounter = {
    .mcp = "leftClickCounter",
    .srg = "field_71429_W",
    .oneclient = "f_12143847",
    .cheatbreaker_1_7_10 = "IllIIIlIIlIIlIlIIlllIIllI",
    .cheatbreaker_1_8_9 = "IllIllIllIIIlIIIlIIIlIlll",
    .laby_1_7_10 = "field_1729",
    .vanilla_1_7_10 = "U",
    .vanilla_1_8_9 = "ag",
};

const Names kRightClickDelay = {
    .mcp = "rightClickDelayTimer",
    .srg = "field_71467_ac",
    .oneclient = "f_98934656",
    .cheatbreaker_1_7_10 = "IlIllIIIIlIlllIIllllIIlll",
    .cheatbreaker_1_8_9 = "IlIIlIIlIIIIIllllIIIIIIII",
    .laby_1_7_10 = "field_1755",
    .vanilla_1_7_10 = "ad",
    .vanilla_1_8_9 = "ap",
};

const Names kObjectMouseOver = {
    .mcp = "objectMouseOver",
    .srg = "field_71476_x",
    .oneclient = "f_81460813",
    .cheatbreaker_1_7_10 = "IlIllIlIIlIllIIIIlIIIlllI",
    .cheatbreaker_1_8_9 = "IlllIlllIlIlIlllIIIIlIIlI",
    .laby_1_7_10 = "field_1765",
    .vanilla_1_7_10 = "t",
    .vanilla_1_8_9 = "s",
};

const Names kMotionX = {
    .mcp = "motionX",
    .srg = "field_70159_w",
    .oneclient = "f_24826402",
    .cheatbreaker_1_7_10 = "IlIlIlIlIlllIIIlIIllIIIlI",
    .cheatbreaker_1_8_9 = "IllllIIIlIIlIllIlIIIIlIlI",
    .laby_1_7_10 = "field_3940",
    .vanilla_1_7_10 = "v",
    .vanilla_1_8_9 = "v",
};

const Names kMotionZ = {
    .mcp = "motionZ",
    .srg = "field_70179_y",
    .oneclient = "f_21201587",
    .cheatbreaker_1_7_10 = "IllIlIIIIllllIIllIIIlIIII",
    .cheatbreaker_1_8_9 = "IllIllIIlIllIIllIIlllIIII",
    .laby_1_7_10 = "field_3942",
    .vanilla_1_7_10 = "x",
    .vanilla_1_8_9 = "x",
};

const Names kOnGround = {
    .mcp = "onGround",
    .srg = "field_70122_E",
    .oneclient = "f_47825615",
    .cheatbreaker_1_7_10 = "IlIIIIlIIIllIlIlIllIlIIIl",
    .cheatbreaker_1_8_9 = "IlllIllIIIllIllIlllIIIIll",
    .vanilla_1_7_10 = "D",
    .vanilla_1_8_9 = "C",
};

const Names kHurtTime = {
    .mcp = "hurtTime",
    .srg = "field_70737_aN",
    .oneclient = "f_51635995",
    .cheatbreaker_1_7_10 = "IllIllIllIIIIIlIIlIlIIllI",
    .cheatbreaker_1_8_9 = "IllIlIIlIIllllllIIlIllIII",
    .vanilla_1_7_10 = "ax",
    .vanilla_1_8_9 = "au",
};

const Names kJumpTicks = {
    .mcp = "jumpTicks",
    .srg = "field_70773_bE",
    .oneclient = "f_72766308",
    .cheatbreaker_1_7_10 = "IllIIlIIIIIlIIlIIIIllIIII",
    .cheatbreaker_1_8_9 = "IllIlIIIIllllIIIllIIIlIIl",
    .vanilla_1_7_10 = "bq",
    .vanilla_1_8_9 = "bn",
};

const Names kActivePotions = {
    .mcp = "activePotionsMap",
    .srg = "field_70713_bf",
    .oneclient = "f_48626175",
    .cheatbreaker_1_7_10 = "IlIIllIIlIIIIIlIlIIlIIIll",
    .cheatbreaker_1_8_9 = "IlIIlllIllIIllIllIIIIIllI",
    .fabric_1_7_10 = "field_6797",
    .fabric_1_8_9 = "field_11913",
    .vanilla_1_7_10 = "f",
    .vanilla_1_8_9 = "g",
};

const Names kMoveStrafing = {
    .mcp = "moveStrafing",
    .srg = "field_70702_br",
    .oneclient = "f_33223369",
    .cheatbreaker_1_7_10 = "IllllIlIllllIIlIIIIIIllII",
    .cheatbreaker_1_8_9 = "IlIIIllllIllIIIlIlIIIIlIl",
    .vanilla_1_7_10 = "bd",
    .vanilla_1_8_9 = "aZ",
};

struct ScreenMethods {
    std::string draw;
    bool draw_named = false;
    std::string pause;
    int pause_score = 0;
    std::string key_typed;
    std::string handle_keyboard;
    std::string handle_input;
    std::string handle_mouse;
};

bool name_matches(const std::string& name, const Names& names) {
    std::vector<const char*> candidates = name_candidates(names);

    return std::find(candidates.begin(), candidates.end(), name) != candidates.end();
}

template<typename Info>
std::string pick_member(const std::vector<Info>& members, const Names& names, const std::string& sig, bool allow_fallback = true) {
    std::string first;

    for(const Info& member : members) {
        if(member.sig != sig) {
            continue;
        }

        if(name_matches(member.name, names)) {
            return member.name;
        }

        first = first.empty() ? member.name : first;
    }

    return allow_fallback ? first : "";
}

template<typename Attempt> void try_fields(const std::vector<ju::FieldInfo>& fields, const Names& names, Attempt attempt) {
    for(const ju::FieldInfo& field : fields) {
        if(name_matches(field.name, names) && attempt(field)) {
            return;
        }
    }

    for(const ju::FieldInfo& field : fields) {
        if(attempt(field)) {
            return;
        }
    }
}

template<typename Visit> void walk_hierarchy(JNIEnv* env, jclass start, Visit visit) {
    jclass current = static_cast<jclass>(env->NewLocalRef(start));

    while(current) {
        jclass parent = env->GetSuperclass(current);
        bool done = !parent || visit(current);
        env->DeleteLocalRef(current);
        current = done ? nullptr : parent;

        if(done) {
            ju::drop(env, {parent});
        }
    }
}

std::vector<std::string> names_with_sig(jvmtiEnv* jvmti, jclass cls, const char* sig) {
    std::vector<std::string> found;

    for(const ju::FieldInfo& field : ju::fields_of(jvmti, cls, false)) {
        if(field.sig == sig) {
            found.push_back(field.name);
        }
    }

    return found;
}

std::string first_named(const std::vector<std::string>& available, const Names& names) {
    for(const std::string& name : available) {
        if(name_matches(name, names)) {
            return name;
        }
    }

    return "";
}

std::string keybind_sig_in(jvmtiEnv* jvmti, jclass settings) {
    std::map<std::string, int> type_counts;

    for(const ju::FieldInfo& field : ju::fields_of(jvmti, settings, false)) {
        type_counts[field.sig] += field.sig[0] == 'L' ? 1 : 0;
    }

    for(const auto& [sig, count] : type_counts) {
        if(count >= 10 && sig.rfind("Ljava/", 0) != 0) {
            return sig;
        }
    }

    return "";
}

bool is_minecraft_candidate(jvmtiEnv* jvmti, jclass cls, const std::string& sig) {
    if(sig[0] != 'L' || sig.find('/') != std::string::npos) {
        return false;
    }

    for(const ju::MethodInfo& method : ju::methods_of(jvmti, cls)) {
        if((method.mods & ju::kStatic) && method.sig == "()" + sig) {
            return true;
        }
    }

    return false;
}

ScreenMethods scan_screen_methods(jvmtiEnv* jvmti, jvmtiEnv* bytecode_jvmti, jclass cls) {
    ScreenMethods scan;

    for(const ju::MethodInfo& method : ju::methods_of(jvmti, cls)) {
        bool usable = !(method.mods & (ju::kStatic | kPrivate));
        bool is_handler = usable && method.sig == "()V";

        if(usable && method.sig == "(IIF)V" && !(method.mods & kFinal)) {
            bool named = name_matches(method.name, kDrawScreen);
            scan.draw = scan.draw.empty() || named || !scan.draw_named ? method.name : scan.draw;
            scan.draw_named = scan.draw_named || named;
        }

        if(usable && method.sig == "(CI)V") {
            scan.key_typed = method.name;
        }

        if(is_handler && name_matches(method.name, kHandleKeyboard)) {
            scan.handle_keyboard = method.name;
        }

        if(is_handler && name_matches(method.name, kHandleInput)) {
            scan.handle_input = method.name;
        }

        if(is_handler && name_matches(method.name, kHandleMouse)) {
            scan.handle_mouse = method.name;
        }

        bool pause_candidate = usable && method.sig == "()Z" && !(method.mods & (kFinal | kNative | kAbstract));
        bool pause_named = pause_candidate && name_matches(method.name, kPauseGame);
        jint length = 0;
        unsigned char* bytes = nullptr;
        bool has_bytes = pause_candidate && !pause_named && bytecode_jvmti &&
                         bytecode_jvmti->GetBytecodes(method.id, &length, &bytes) == JVMTI_ERROR_NONE && bytes;
        bool returns_true = has_bytes && length == 2 && bytes[0] == 0x04 && bytes[1] == 0xAC;
        int score = pause_candidate ? 1 : 0;
        score = returns_true ? 2 : score;
        score = pause_named ? 3 : score;

        if(has_bytes) {
            ju::jfree(bytecode_jvmti, bytes);
        }

        if(score > scan.pause_score) {
            scan.pause_score = score;
            scan.pause = method.name;
        }
    }

    return scan;
}

std::vector<std::string> float_fields_of_type(JNIEnv* env, jvmtiEnv* jvmti, const std::string& sig) {
    jclass type =
        sig[0] == 'L' && sig.rfind("Ljava/", 0) != 0 ? McNames::instance().find_class(env, ju::strip_sig(sig.c_str()).c_str()) : nullptr;

    if(!type) {
        return {};
    }

    std::vector<std::string> floats = names_with_sig(jvmti, type, "F");
    env->DeleteLocalRef(type);

    return floats;
}
}

std::vector<const char*> name_candidates(const Names& names) {
    const char* minecraft = McNames::instance().minecraft_class;
    bool on_1_7_10 = minecraft && std::strcmp(minecraft, "bao") == 0;
    bool on_1_8_9 = minecraft && std::strcmp(minecraft, "ave") == 0;
    std::vector<const char*> candidates = {
        names.mcp,
        names.srg,
        names.oneclient,
        names.cheatbreaker_1_7_10,
        names.cheatbreaker_1_8_9,
        names.laby_1_7_10,
        names.fabric_1_7_10,
        names.fabric_1_8_9,
        on_1_7_10 ? names.vanilla_1_7_10 : nullptr,
        on_1_8_9 ? names.vanilla_1_8_9 : nullptr,
    };
    candidates.erase(std::remove(candidates.begin(), candidates.end(), nullptr), candidates.end());

    return candidates;
}

McNames& McNames::instance() {
    static McNames names;

    return names;
}

const char* McNames::store(const std::string& text) {
    if(text.empty()) {
        return nullptr;
    }

    std::lock_guard<std::mutex> lock(strings_mutex);
    strings.push_back(text);

    return strings.back().c_str();
}

jclass McNames::load_from_game(JNIEnv* env, const char* name) {
    jclass loader_class = classloader ? env->FindClass("java/lang/ClassLoader") : nullptr;
    jmethodID load_class = ju::method_id(env, loader_class, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");

    if(!load_class) {
        ju::drop(env, {loader_class});

        return nullptr;
    }

    std::string dotted = name;
    std::replace(dotted.begin(), dotted.end(), '/', '.');

    jstring java_name = env->NewStringUTF(dotted.c_str());
    jclass cls = static_cast<jclass>(env->CallObjectMethod(classloader, load_class, java_name));
    ju::drop(env, {java_name, loader_class});

    return ju::clear(env) ? nullptr : cls;
}

jclass McNames::find_class(JNIEnv* env, const char* name) {
    if(!name) {
        return nullptr;
    }

    jclass cls = std::string(name).rfind("org/lwjgl/input/", 0) == 0 ? load_from_game(env, name) : nullptr;

    if(cls) {
        return cls;
    }

    cls = env->FindClass(name);

    if(!ju::clear(env) && cls) {
        return cls;
    }

    return load_from_game(env, name);
}

void McNames::detect(JNIEnv* env) {
    std::lock_guard<std::mutex> lock(detect_mutex);
    static int attempts = 0;
    static jvmtiEnv* bytecode_jvmti = nullptr;

    if(ready && player_field && living_class && movement_input_field) {
        return;
    }

    attempts++;
    jvmtiEnv* jvmti = ju::jvmti(env);

    if((attempts > 1 && attempts % 60 != 0) || !jvmti) {
        return;
    }

    jclass minecraft = env->FindClass("net/minecraft/client/Minecraft");
    jint class_count = 0;
    jclass* classes = nullptr;

    if(ju::clear(env) || !minecraft) {
        minecraft = nullptr;
        jvmti->GetLoadedClasses(&class_count, &classes);
    }

    jclass best = nullptr;
    jint best_fields = 0;

    for(int i = 0; i < class_count && best_fields < 1000; i++) {
        char* raw = nullptr;
        jvmti->GetClassSignature(classes[i], &raw, nullptr);
        std::string sig = raw ? raw : "";
        ju::jfree(jvmti, raw);

        if(sig == "Lnet/minecraft/client/Minecraft;") {
            best = classes[i];
            best_fields = 1000;
        }

        if(sig.empty() || best_fields == 1000 || !is_minecraft_candidate(jvmti, classes[i], sig)) {
            continue;
        }

        jint field_count = 0;
        jfieldID* field_ids = nullptr;
        jvmti->GetClassFields(classes[i], &field_count, &field_ids);
        ju::jfree(jvmti, field_ids);

        if(field_count > best_fields) {
            best = classes[i];
            best_fields = field_count;
        }
    }

    if(!minecraft && best_fields >= 50) {
        minecraft = static_cast<jclass>(env->NewLocalRef(best));
    }

    ju::jfree(jvmti, classes);

    if(!minecraft) {
        return;
    }

    jclass class_class = env->FindClass("java/lang/Class");
    jmethodID get_loader = ju::method_id(env, class_class, "getClassLoader", "()Ljava/lang/ClassLoader;");
    jobject loader = get_loader ? env->CallObjectMethod(minecraft, get_loader) : nullptr;

    if(!ju::clear(env) && loader && (!classloader || !env->IsSameObject(classloader, loader))) {
        classloader = env->NewGlobalRef(loader);
    }

    ju::drop(env, {loader, class_class});

    std::string name = ju::class_name(jvmti, minecraft);
    std::string minecraft_type = "L" + name + ";";
    std::vector<ju::MethodInfo> methods = ju::methods_of(jvmti, minecraft);
    minecraft_class = store(name);
    get_minecraft_sig = store("()" + minecraft_type);
    get_minecraft_name = store(pick_member(methods, kGetMinecraft, get_minecraft_sig));

    if(!get_minecraft_name) {
        wraith_log << "[Wraith] Could not find getMinecraft() on " << name << std::endl;
        env->DeleteLocalRef(minecraft);

        return;
    }

    std::vector<ju::FieldInfo> fields = ju::fields_of(jvmti, minecraft, false);
    JavaVM* vm = nullptr;
    env->GetJavaVM(&vm);
    jvmtiCapabilities capabilities{};
    capabilities.can_get_bytecodes = 1;

    if(!bytecode_jvmti && vm && vm->GetEnv(reinterpret_cast<void**>(&bytecode_jvmti), JVMTI_VERSION_1_0) == JNI_OK) {
        bytecode_jvmti->AddCapabilities(&capabilities);
    }

    try_fields(fields, kCurrentScreen, [&](const ju::FieldInfo& field) {
        bool usable = field.sig[0] == 'L' && field.sig != minecraft_type && !(field.mods & ju::kStatic);
        std::string type = ju::strip_sig(field.sig.c_str());
        jclass screen = usable ? find_class(env, type.c_str()) : nullptr;
        ScreenMethods scan = screen ? scan_screen_methods(jvmti, bytecode_jvmti, screen) : ScreenMethods();

        if(scan.draw.empty()) {
            ju::drop(env, {screen});

            return false;
        }

        std::vector<ju::FieldInfo> screen_fields = ju::fields_of(jvmti, screen, true);
        auto minecraft_ref = std::find_if(screen_fields.begin(), screen_fields.end(), [&](const ju::FieldInfo& member) {
            return member.sig == minecraft_type;
        });

        screen_class = store(type);
        screen_field = store(field.name);
        screen_sig = store(field.sig);
        draw_screen_name = store(scan.draw);
        pause_game_name = store(scan.pause);
        key_typed_name = store(scan.key_typed);
        handle_keyboard_name = store(scan.handle_keyboard);
        handle_input_name = store(scan.handle_input);
        handle_mouse_name = store(scan.handle_mouse);
        screen_minecraft_field = minecraft_ref == screen_fields.end() ? nullptr : store(minecraft_ref->name);
        screen_minecraft_sig = screen_minecraft_field ? store(minecraft_type) : nullptr;
        env->DeleteLocalRef(screen);

        return true;
    });

    std::vector<ju::MethodInfo> instance_methods;

    for(const ju::MethodInfo& method : methods) {
        if(!(method.mods & ju::kStatic)) {
            instance_methods.push_back(method);
        }
    }

    std::string display_sig = screen_sig ? std::string("(") + screen_sig + ")V" : "";
    display_screen_name = screen_sig ? store(pick_member(instance_methods, kDisplayScreen, display_sig)) : nullptr;
    display_screen_sig = store(display_sig);

    try_fields(fields, kGameSettings, [&](const ju::FieldInfo& field) {
        bool usable = field.sig[0] == 'L' && !(screen_field && field.name == screen_field);
        std::string type = ju::strip_sig(field.sig.c_str());
        jclass settings = usable ? find_class(env, type.c_str()) : nullptr;
        std::string keybind_sig = settings ? keybind_sig_in(jvmti, settings) : "";
        ju::drop(env, {settings});

        if(keybind_sig.empty()) {
            return false;
        }

        settings_class = store(type);
        settings_field = store(field.name);
        settings_sig = store(field.sig);
        keybind_class = store(ju::strip_sig(keybind_sig.c_str()));

        return true;
    });

    jclass keybind = find_class(env, keybind_class);

    if(keybind) {
        std::vector<ju::FieldInfo> keybind_fields = ju::fields_of(jvmti, keybind);
        std::vector<ju::MethodInfo> keybind_methods = ju::methods_of(jvmti, keybind);
        keybind_description_field = store(pick_member(keybind_fields, kKeybindDescription, "Ljava/lang/String;"));
        keybind_pressed_field = store(pick_member(keybind_fields, kKeybindPressed, "Z"));
        set_key_state_name = store(pick_member(keybind_methods, kSetKeyState, "(IZ)V"));
        unpress_all_name = store(pick_member(keybind_methods, kUnpressAllKeys, "()V", false));
        keybind_code_field = store(pick_member(keybind_fields, kKeybindCode, "I", false));
        keybind_press_time_field = store(pick_member(keybind_fields, kPressTime, "I", false));
        on_tick_name = store(pick_member(keybind_methods, kOnTick, "(I)V", false));
        env->DeleteLocalRef(keybind);
    }

    try_fields(fields, kPlayer, [&](const ju::FieldInfo& field) {
        return detect_player(env, jvmti, field);
    });

    in_game_focus_field = store(pick_member(fields, kInGameFocus, "Z", false));
    left_click_counter_field = store(pick_member(fields, kLeftClickCounter, "I", false));
    right_click_delay_field = store(pick_member(fields, kRightClickDelay, "I", false));

    for(const ju::FieldInfo& field : fields) {
        if(!hit_type_field && field.sig[0] == 'L' && name_matches(field.name, kObjectMouseOver)) {
            detect_crosshair(env, jvmti, field);
        }
    }

    minecraft_field = store(pick_member(fields, kTheMinecraft, minecraft_type));
    minecraft_sig = minecraft_field ? store(minecraft_type) : nullptr;

    jmethodID getter = in_game_focus_field ? nullptr : env->GetStaticMethodID(minecraft, get_minecraft_name, get_minecraft_sig);
    jobject instance = !ju::clear(env) && getter ? env->CallStaticObjectMethod(minecraft, getter) : nullptr;

    for(size_t i = 0; !ju::clear(env) && instance && !in_game_focus_field && i < fields.size(); i++) {
        bool is_true_flag = fields[i].sig == "Z" && !(fields[i].mods & ju::kStatic) && env->GetBooleanField(instance, fields[i].id);

        if(is_true_flag) {
            in_game_focus_field = store(fields[i].name);
        }
    }

    ju::drop(env, {instance, minecraft});
    ready = screen_class && screen_field;
    wraith_log << "[Wraith] Detection " << (ready ? "OK" : "incomplete") << ": minecraft=" << name
               << " screen=" << (screen_field ? screen_field : "?") << " player=" << (player_field ? player_field : "?")
               << " keybind=" << (keybind_class ? keybind_class : "?") << std::endl;
}

bool McNames::detect_player(JNIEnv* env, jvmtiEnv* jvmti, const ju::FieldInfo& field) {
    bool taken = (screen_field && field.name == screen_field) || (settings_field && field.name == settings_field);
    std::string type = ju::strip_sig(field.sig.c_str());
    jclass player = field.sig[0] == 'L' && !taken ? find_class(env, type.c_str()) : nullptr;
    std::string entity;
    int depth = 0;

    if(!player) {
        return false;
    }

    walk_hierarchy(env, player, [&](jclass cls) {
        if(depth >= 3 && names_with_sig(jvmti, cls, "D").size() >= 6) {
            entity = ju::class_name(jvmti, cls);
        }

        depth++;

        return false;
    });

    if(entity.empty()) {
        env->DeleteLocalRef(player);

        return false;
    }

    entity_class = store(entity);
    player_field = store(field.name);
    player_sig = store(field.sig);
    player_class = store(type);

    walk_hierarchy(env, player, [&](jclass cls) {
        std::vector<std::string> floats = names_with_sig(jvmti, cls, "F");
        std::string forward = first_named(floats, kMoveForward);
        std::string strafe = first_named(floats, kMoveStrafing);

        if(forward.empty() || strafe.empty()) {
            return false;
        }

        living_class = store(ju::class_name(jvmti, cls));
        living_forward_field = store(forward);
        living_strafe_field = store(strafe);

        return true;
    });

    walk_hierarchy(env, player, [&](jclass cls) {
        jclass parent = living_class ? nullptr : env->GetSuperclass(cls);
        bool extends_entity = parent && ju::class_name(jvmti, parent) == entity;
        std::vector<std::string> floats = extends_entity ? names_with_sig(jvmti, cls, "F") : std::vector<std::string>();
        ju::drop(env, {parent});

        if(floats.size() < 2) {
            return extends_entity || living_class;
        }

        living_class = store(ju::class_name(jvmti, cls));
        living_strafe_field = store(floats[floats.size() - 2]);
        living_forward_field = store(floats[floats.size() - 1]);

        return true;
    });

    walk_hierarchy(env, player, [&](jclass cls) {
        for(const ju::FieldInfo& member : ju::fields_of(jvmti, cls, false)) {
            std::vector<std::string> floats = float_fields_of_type(env, jvmti, member.sig);

            if(floats.size() != 2) {
                continue;
            }

            std::string strafe = first_named(floats, kInputStrafe);
            std::string forward = first_named(floats, kInputForward);
            movement_input_class = store(ju::strip_sig(member.sig.c_str()));
            movement_input_field = store(member.name);
            movement_input_sig = store(member.sig);
            input_strafe_field = store(strafe.empty() ? floats[0] : strafe);
            input_forward_field = store(forward.empty() ? floats[1] : forward);

            return true;
        }

        return false;
    });

    jclass entity_cls = find_class(env, entity_class);
    jclass living_cls = living_class ? find_class(env, living_class) : nullptr;
    std::vector<ju::FieldInfo> entity_fields = entity_cls ? ju::fields_of(jvmti, entity_cls) : std::vector<ju::FieldInfo>();
    std::vector<ju::FieldInfo> living_fields = living_cls ? ju::fields_of(jvmti, living_cls) : std::vector<ju::FieldInfo>();
    motion_x_field = store(pick_member(entity_fields, kMotionX, "D", false));
    motion_z_field = store(pick_member(entity_fields, kMotionZ, "D", false));
    on_ground_field = store(pick_member(entity_fields, kOnGround, "Z", false));
    hurt_time_field = store(pick_member(living_fields, kHurtTime, "I", false));
    jump_ticks_field = store(pick_member(living_fields, kJumpTicks, "I", false));

    for(const char* sig : {"Ljava/util/HashMap;", "Ljava/util/Map;"}) {
        std::string name = pick_member(living_fields, kActivePotions, sig);

        if(name.empty() || (potion_map_field && name_matches(potion_map_field, kActivePotions))) {
            continue;
        }

        potion_map_field = store(name);
        potion_map_sig = sig;
    }

    ju::drop(env, {living_cls, entity_cls, player});

    return true;
}

void McNames::detect_crosshair(JNIEnv* env, jvmtiEnv* jvmti, const ju::FieldInfo& field) {
    jclass hit_class = find_class(env, ju::strip_sig(field.sig.c_str()).c_str());
    std::vector<ju::FieldInfo> hit_fields = hit_class ? ju::fields_of(jvmti, hit_class, true) : std::vector<ju::FieldInfo>();
    ju::drop(env, {hit_class});

    for(const ju::FieldInfo& member : hit_fields) {
        jclass type = member.sig[0] == 'L' && member.sig.rfind("Ljava/", 0) != 0
                          ? find_class(env, ju::strip_sig(member.sig.c_str()).c_str())
                          : nullptr;
        size_t constants = type ? names_with_sig(jvmti, type, member.sig.c_str()).size() : 0;
        ju::drop(env, {type});

        if(constants == 3) {
            object_mouse_over_field = store(field.name);
            object_mouse_over_sig = store(field.sig);
            hit_type_field = store(member.name);
            hit_type_sig = store(member.sig);

            return;
        }
    }
}
}
