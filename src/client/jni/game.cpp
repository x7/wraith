#include "game.h"
#include "chat.h"
#include "jni_util.h"
#include "mc_mappings.h"
#include "../core/log.h"

#include "../platform/dynamic.h"
#include <iterator>
#include <mutex>
#include <vector>

namespace wraith {
namespace {
using GetCreatedJavaVMs = jint (*)(JavaVM**, jsize, jsize*);

const Names kAddChatMessage = {
    .mcp = "addChatMessage",
    .srg = "func_145747_a",
    .oneclient = "m_28323918",
    .cheatbreaker_1_7_10 = "IllIIIlIIlIIlIlIIlllIIllI",
    .cheatbreaker_1_8_9 = "IllIIIllIIlIIIIIllllIIlII",
    .vanilla_1_7_10 = "a",
    .vanilla_1_8_9 = "a",
};

const char* const kChatSigs[] = {"(Lnet/minecraft/util/IChatComponent;)V", "(Lnet/minecraft/unmapped/C_95231345;)V", "(Leu;)V", "(Lfj;)V",
    "(LIlIlllIllIIllIIIlllIllIIl;)V", "(LIllIllIlIIllIIlIllIlllIlI;)V"};
const char* const kComponentClasses[] = {"net/minecraft/util/ChatComponentText", "net/minecraft/unmapped/C_69136080", "fa",
    "IlllllIIIIIlIIIlllllIlIll", "IllIIlllIIIIlllllIIlllIll"};
constexpr size_t kChatSigCount = std::size(kChatSigs);

std::mutex chat_mutex;
std::vector<std::string> pending_chat;
bool chat_resolved = false;
jmethodID add_chat = nullptr;
jclass component_class = nullptr;
jmethodID component_ctor = nullptr;

jobject read_object(JNIEnv* env, jobject owner, jfieldID fid) {
    jobject value = env && owner && fid ? env->GetObjectField(owner, fid) : nullptr;

    return env && jni_util::clear(env) ? nullptr : value;
}

jmethodID string_ctor(JNIEnv* env, jclass cls, jclass param_class) {
    bool accepts = cls && env->IsAssignableFrom(cls, param_class);

    return accepts ? jni_util::method_id(env, cls, "<init>", "(Ljava/lang/String;)V") : nullptr;
}

void resolve_chat(JNIEnv* env, jobject player) {
    chat_resolved = true;
    jclass player_class = env->GetObjectClass(player);
    std::vector<const char*> names = name_candidates(kAddChatMessage);
    const char* add_chat_sig = nullptr;

    for(size_t i = 0; !add_chat && i < names.size() * kChatSigCount; i++) {
        add_chat_sig = kChatSigs[i % kChatSigCount];
        add_chat = jni_util::method_id(env, player_class, names[i / kChatSigCount], add_chat_sig);
    }

    env->DeleteLocalRef(player_class);

    if(!add_chat) {
        wraith_log << "[Wraith] Chat: addChatMessage not found" << std::endl;

        return;
    }

    std::string param_sig = add_chat_sig;
    std::string param_name = jni_util::strip_sig(param_sig.substr(1, param_sig.size() - 3).c_str());
    jclass param_class = McNames::instance().find_class(env, param_name.c_str());
    jclass found = nullptr;

    for(size_t i = 0; param_class && !found && i < std::size(kComponentClasses); i++) {
        jclass candidate = McNames::instance().find_class(env, kComponentClasses[i]);
        component_ctor = string_ctor(env, candidate, param_class);
        found = component_ctor ? candidate : nullptr;

        if(!found) {
            jni_util::drop(env, {candidate});
        }
    }

    jvmtiEnv* jvmti = jni_util::jvmti(env);
    jint class_count = 0;
    jclass* classes = nullptr;

    if(!found && param_class && jvmti) {
        jvmti->GetLoadedClasses(&class_count, &classes);
    }

    for(int i = 0; i < class_count && !found; i++) {
        jint status = 0;
        jvmti->GetClassStatus(classes[i], &status);
        bool real_class = !(status & (JVMTI_CLASS_STATUS_ARRAY | JVMTI_CLASS_STATUS_PRIMITIVE));
        component_ctor = real_class ? string_ctor(env, classes[i], param_class) : nullptr;
        found = component_ctor ? static_cast<jclass>(env->NewLocalRef(classes[i])) : nullptr;
    }

    jni_util::jfree(jvmti, classes);
    component_class = found ? static_cast<jclass>(env->NewGlobalRef(found)) : nullptr;
    jni_util::drop(env, {found, param_class});

    wraith_log << "[Wraith] Chat ready: " << (component_class ? "OK" : "no component class") << std::endl;
}
}

Game& Game::instance() {
    static Game game;

    return game;
}

JNIEnv* Game::env() {
    JNIEnv* jni = nullptr;

    if(!jvm || jvm->GetEnv(reinterpret_cast<void**>(&jni), JNI_VERSION_1_6) != JNI_EDETACHED) {
        return jni;
    }

    if(jvm->AttachCurrentThreadAsDaemon(reinterpret_cast<void**>(&jni), nullptr) != JNI_OK) {
        return nullptr;
    }

    return jni;
}

bool Game::try_init() {
    if(ready) {

        McNames& names = McNames::instance();
        if(!player_fid || !names.movement_input_field) {
            JNIEnv* jni = env();
            if(jni) {
                names.detect(jni);
                jclass cls = jni->GetObjectClass(minecraft_instance);
                player_fid = jni_util::field_id(jni, cls, names.player_field, names.player_sig);
                jni_util::drop(jni, {cls});
            }
        }
        return true;
    }

    auto get_vms = jvm ? nullptr : reinterpret_cast<GetCreatedJavaVMs>(dlsym(RTLD_DEFAULT, "JNI_GetCreatedJavaVMs"));
    jsize vm_count = 0;

    if(get_vms) {
        get_vms(&jvm, 1, &vm_count);
    }

    JNIEnv* jni = env();

    if(!jni) {
        return false;
    }

    attempts++;
    McNames& names = McNames::instance();
    names.detect(jni);

    jclass minecraft_class = names.is_ready() ? names.find_class(jni, names.minecraft_class) : nullptr;
    jmethodID getter =
        minecraft_class ? jni->GetStaticMethodID(minecraft_class, names.get_minecraft_name, names.get_minecraft_sig) : nullptr;
    jobject minecraft = !jni_util::clear(jni) && getter ? jni->CallStaticObjectMethod(minecraft_class, getter) : nullptr;
    minecraft = jni_util::clear(jni) ? nullptr : minecraft;

    jfieldID static_fid = minecraft_class && !minecraft && names.minecraft_field
                              ? jni->GetStaticFieldID(minecraft_class, names.minecraft_field, names.minecraft_sig)
                              : nullptr;
    minecraft = !jni_util::clear(jni) && static_fid ? jni->GetStaticObjectField(minecraft_class, static_fid) : minecraft;
    jni_util::clear(jni);

    if(minecraft) {
        minecraft_instance = jni->NewGlobalRef(minecraft);
        player_fid = jni_util::field_id(jni, minecraft_class, names.player_field, names.player_sig);
        screen_fid = jni_util::field_id(jni, minecraft_class, names.screen_field, names.screen_sig);
        ready = true;
    }

    const char* status = !names.is_ready()
                             ? "mappings not detected yet"
                             : (!minecraft_class ? "Minecraft class not found" : "Minecraft instance is null, game still loading?");

    if(ready || attempts <= 3 || attempts % 300 == 0) {
        wraith_log << "[Wraith] JNI init #" << attempts << ": " << (ready ? "ready" : status) << std::endl;
    }

    jni_util::drop(jni, {minecraft, minecraft_class});

    return ready;
}

void Game::release() {
    JNIEnv* jni = env();

    for(jobject global : {minecraft_instance, static_cast<jobject>(component_class)}) {
        if(jni && global) {
            jni->DeleteGlobalRef(global);
        }
    }

    minecraft_instance = nullptr;
    component_class = nullptr;
    player_fid = nullptr;
    screen_fid = nullptr;
    ready = false;
    attempts = 0;
    chat_resolved = false;
    add_chat = nullptr;
}

jobject Game::local_player(JNIEnv* env) {
    return read_object(env, minecraft_instance, player_fid);
}

bool Game::in_world(JNIEnv* env) {
    jobject player = local_player(env);
    bool found = player != nullptr;
    jni_util::drop(env, {player});

    return found;
}

jobject Game::current_screen(JNIEnv* env) {
    return read_object(env, minecraft_instance, screen_fid);
}

void Game::resolve_hit(JNIEnv* env) {
    McNames& names = McNames::instance();
    jclass minecraft_class = env->GetObjectClass(minecraft_instance);
    jclass hit_class = names.object_mouse_over_sig ? names.find_class(env, jni_util::strip_sig(names.object_mouse_over_sig).c_str()) : nullptr;
    jclass enum_class = env->FindClass("java/lang/Enum");
    mouse_over_fid = jni_util::field_id(env, minecraft_class, names.object_mouse_over_field, names.object_mouse_over_sig);
    hit_type_fid = jni_util::field_id(env, hit_class, names.hit_type_field, names.hit_type_sig);
    ordinal_mid = jni_util::method_id(env, enum_class, "ordinal", "()I");
    std::string entity_sig = names.entity_class ? "L" + std::string(names.entity_class) + ";" : "";
    hit_entity_fid = hit_class && !entity_sig.empty() ? jni_util::field_of_type(env, hit_class, entity_sig) : nullptr;

    hit_resolved = true;
    jni_util::drop(env, {enum_class, hit_class, minecraft_class});
}

jobject Game::mouse_over(JNIEnv* env) {
    if(!hit_resolved) {
        resolve_hit(env);
    }

    return read_object(env, minecraft_instance, mouse_over_fid);
}

Hit Game::hit_of(JNIEnv* env, jobject mouse_over) {
    jobject hit_type = mouse_over && hit_type_fid && ordinal_mid ? env->GetObjectField(mouse_over, hit_type_fid) : nullptr;
    jint kind = hit_type ? env->CallIntMethod(hit_type, ordinal_mid) : -1;
    jni_util::drop(env, {hit_type});

    if(jni_util::clear(env) || kind < 0 || kind > 2) {
        return Hit::Unknown;
    }

    return static_cast<Hit>(kind);
}

jobject Game::hit_entity(JNIEnv* env, jobject mouse_over) {
    return mouse_over && hit_entity_fid ? env->GetObjectField(mouse_over, hit_entity_fid) : nullptr;
}

jobject Game::looked_at(JNIEnv* env, Hit& hit) {
    jobject over = mouse_over(env);
    hit = over ? hit_of(env, over) : Hit::Miss;
    jobject entity = hit == Hit::Entity ? hit_entity(env, over) : nullptr;
    jni_util::drop(env, {over});

    return entity;
}

void chat::queue(const std::string& message) {
    std::lock_guard<std::mutex> lock(chat_mutex);
    pending_chat.push_back(message);
}

bool chat::has_pending() {
    std::lock_guard<std::mutex> lock(chat_mutex);

    return !pending_chat.empty();
}

void chat::flush(JNIEnv* env) {
    static int frame = 0;
    static int failures = 0;
    jobject player = ++frame % 60 == 0 ? Game::instance().local_player(env) : nullptr;

    if(!player) {
        return;
    }

    if(!chat_resolved) {
        resolve_chat(env, player);
    }

    std::vector<std::string> messages;
    std::vector<std::string> unsent;

    {
        std::lock_guard<std::mutex> lock(chat_mutex);
        messages.swap(pending_chat);
    }

    for(const std::string& message : messages) {
        jstring text = env->NewStringUTF(message.c_str());
        jobject component = component_class ? env->NewObject(component_class, component_ctor, text) : nullptr;
        bool sent = !jni_util::clear(env) && component && add_chat;

        if(sent) {
            env->CallVoidMethod(player, add_chat, component);
            sent = !jni_util::clear(env);
        }

        jni_util::drop(env, {component, text});

        if(!sent) {
            unsent.push_back(message);
        }
    }

    env->DeleteLocalRef(player);
    failures = unsent.empty() ? 0 : failures + 1;

    if(failures > 3) {
        failures = 0;
        unsent.clear();
    }

    std::lock_guard<std::mutex> lock(chat_mutex);
    pending_chat.insert(pending_chat.begin(), unsent.begin(), unsent.end());
}
}
