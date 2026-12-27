#include "item_icons.h"
#include "../core/log.h"
#include "../gui/gui.h"
#include "class_patch.h"
#include "game.h"
#include "jni_util.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace wraith::item_icons {
namespace {
struct Atlas {
    jobject obj;
    jobject missing;
    jint gl;
};

struct Face {
    float pts[8];
    int shade;
};

constexpr int kPotion = 373;
constexpr int kSplash = 16384;
constexpr jint kInterface = 0x0200;
constexpr jsize kMaxMapScan = 4096;

const char* kPlaceSig = "(IIIIZ)V";
const char* const kOverlayNames[] = {"minecraft:items/potion_overlay", "potion_overlay"};
const char* const kBottleNames[] = {"minecraft:items/potion_bottle_drinkable", "potion_bottle_drinkable"};
const char* const kSplashNames[] = {"minecraft:items/potion_bottle_splash", "potion_bottle_splash"};
const ImU32 kPotionColors[16] = {
    IM_COL32(56, 93, 198, 255), IM_COL32(205, 92, 171, 255), IM_COL32(124, 175, 198, 255), IM_COL32(228, 154, 58, 255),
    IM_COL32(78, 147, 49, 255), IM_COL32(248, 36, 35, 255), IM_COL32(31, 31, 161, 255), IM_COL32(56, 93, 198, 255),
    IM_COL32(72, 77, 72, 255), IM_COL32(147, 36, 35, 255), IM_COL32(90, 108, 129, 255), IM_COL32(34, 255, 76, 255),
    IM_COL32(67, 10, 9, 255), IM_COL32(46, 82, 153, 255), IM_COL32(127, 131, 146, 255), IM_COL32(56, 93, 198, 255),
};
const Face kCube[3] = {
    {{-0.5f, -0.25f, 0.0f, 0.0f, 0.0f, 0.5f, -0.5f, 0.25f}, 158},
    {{0.0f, 0.0f, 0.5f, -0.25f, 0.5f, 0.25f, 0.0f, 0.5f}, 204},
    {{0.0f, -0.5f, 0.5f, -0.25f, 0.0f, 0.0f, -0.5f, -0.25f}, 255},
};
constexpr float kTextureInset = 0.004f;

bool icons_resolved = false;
jmethodID icon_mid = nullptr;
jobject mesher = nullptr;
jmethodID model_mid = nullptr;
jmethodID particle_mid = nullptr;
std::vector<jfieldID> uv_fids;
jfieldID sprite_name_fid = nullptr;
std::string sprite_sig;
jmethodID lookup_mid = nullptr;
jfieldID missing_fid = nullptr;
jfieldID gl_fid = nullptr;
std::vector<Atlas> atlases;
std::unordered_map<int64_t, Icon> icon_cache;
std::unordered_map<std::string, Icon> named_cache;

jclass return_class(JNIEnv* env, jclass owner, const std::string& sig) {
    size_t close = sig.find(")L");

    if(close == std::string::npos) {
        return nullptr;
    }

    return jni_util::load_class(env, owner, sig.substr(close + 2, sig.size() - close - 3));
}

bool is_interface(JNIEnv* env, jclass cls) {
    jint mods = 0;

    return cls && jni_util::jvmti(env)->GetClassModifiers(cls, &mods) == JVMTI_ERROR_NONE && (mods & kInterface);
}

jclass uv_holder(JNIEnv* env, jclass start) {
    jclass holder = nullptr;
    jni_util::walk_hierarchy(env, start, [&](jclass cls) {
        bool found = jni_util::fields_of_type(env, cls, "F").size() >= 4;
        holder = found ? static_cast<jclass>(env->NewLocalRef(cls)) : nullptr;

        return found;
    });

    return holder;
}

int float_getters(JNIEnv* env, jclass cls) {
    int count = 0;

    for(const jni_util::MethodInfo& method : jni_util::methods_of(jni_util::jvmti(env), cls)) {
        count += method.sig == "()F" ? 1 : 0;
    }

    return count;
}

jmethodID icon_getter(JNIEnv* env, jclass stack_class) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(jni_util::jvmti(env), stack_class)) {
        jclass ret = method.sig.rfind("()L", 0) == 0 ? return_class(env, stack_class, method.sig) : nullptr;
        bool icon = is_interface(env, ret) && float_getters(env, ret) >= 4;
        jni_util::drop(env, {ret});

        if(icon) {
            return method.id;
        }
    }

    return nullptr;
}

jmethodID sprite_getter(JNIEnv* env, jclass model) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(jni_util::jvmti(env), model)) {
        jclass ret = method.sig.rfind("()L", 0) == 0 ? return_class(env, model, method.sig) : nullptr;
        jclass holder = ret ? uv_holder(env, ret) : nullptr;
        jni_util::drop(env, {ret, holder});

        if(holder) {
            return method.id;
        }
    }

    return nullptr;
}

jmethodID model_getter(JNIEnv* env, jclass cls, const std::string& stack_sig) {
    std::string prefix = "(" + stack_sig + ")L";

    for(const jni_util::MethodInfo& method : jni_util::methods_of(jni_util::jvmti(env), cls)) {
        jclass ret = method.sig.rfind(prefix, 0) == 0 ? return_class(env, cls, method.sig) : nullptr;
        particle_mid = is_interface(env, ret) ? sprite_getter(env, ret) : nullptr;
        jni_util::drop(env, {ret});

        if(particle_mid) {
            return method.id;
        }
    }

    return nullptr;
}

bool try_mesher(JNIEnv* env, jobject value, const std::string& stack_sig) {
    jclass cls = env->GetObjectClass(value);
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        model_mid = model_getter(env, current, stack_sig);

        return model_mid != nullptr;
    });
    env->DeleteLocalRef(cls);
    mesher = model_mid ? env->NewGlobalRef(value) : nullptr;

    return model_mid != nullptr;
}

bool game_type(const std::string& sig) {
    return sig[0] == 'L' && sig.rfind("Ljava/", 0) != 0;
}

bool map_type(const std::string& sig) {
    return sig == "Ljava/util/Map;";
}

template<typename Visit> bool any_child(JNIEnv* env, jobject parent, bool (*wanted)(const std::string&), Visit visit) {
    jclass cls = env->GetObjectClass(parent);
    bool found = false;

    for(const jni_util::FieldInfo& field : jni_util::fields_of(jni_util::jvmti(env), cls)) {
        jobject value = !found && wanted(field.sig) ? env->GetObjectField(parent, field.id) : nullptr;
        found = value ? visit(value) : found;
        jni_util::drop(env, {value});
    }

    env->DeleteLocalRef(cls);

    return found;
}

bool atlas_class(JNIEnv* env, jclass start) {
    std::string sig = "(Ljava/lang/String;)" + sprite_sig;
    bool found = false;
    jni_util::walk_hierarchy(env, start, [&](jclass cls) {
        for(const jni_util::MethodInfo& method : jni_util::methods_of(jni_util::jvmti(env), cls)) {
            bool match = method.sig == sig;
            lookup_mid = match && !lookup_mid ? method.id : lookup_mid;
            found = found || match;
        }

        missing_fid = found && !missing_fid ? jni_util::field_of_type(env, cls, sprite_sig) : missing_fid;

        return found;
    });

    return found;
}

void add_atlas(JNIEnv* env, jobject obj) {
    for(const Atlas& atlas : atlases) {
        if(env->IsSameObject(atlas.obj, obj)) {
            return;
        }
    }

    jclass base = jni_util::base_class(env, obj);
    std::vector<jfieldID> ints = jni_util::fields_of_type(env, base, "I");
    gl_fid = gl_fid || ints.empty() ? gl_fid : ints[0];
    jobject missing = missing_fid ? env->GetObjectField(obj, missing_fid) : nullptr;
    atlases.push_back({env->NewGlobalRef(obj), missing ? env->NewGlobalRef(missing) : nullptr, gl_fid ? env->GetIntField(obj, gl_fid) : 0});
    jni_util::drop(env, {missing, base});
}

bool scan_map(JNIEnv* env, jobject map) {
    jclass map_class = env->FindClass("java/util/Map");
    jclass collection = env->FindClass("java/util/Collection");
    jobject values = env->CallObjectMethod(map, env->GetMethodID(map_class, "values", "()Ljava/util/Collection;"));
    jobjectArray all = values && !jni_util::clear(env) ? static_cast<jobjectArray>(env->CallObjectMethod(values, env->GetMethodID(collection, "toArray", "()[Ljava/lang/Object;"))) : nullptr;
    jsize count = all && !jni_util::clear(env) ? env->GetArrayLength(all) : 0;

    jclass last = nullptr;
    bool last_atlas = false;

    for(jsize i = 0; i < count && count <= kMaxMapScan; i++) {
        jobject element = env->GetObjectArrayElement(all, i);
        jclass cls = element ? env->GetObjectClass(element) : nullptr;
        bool same = cls && last && env->IsSameObject(cls, last);
        last_atlas = same ? last_atlas : cls && atlas_class(env, cls);

        if(last_atlas) {
            add_atlas(env, element);
        }

        jni_util::drop(env, {last, element});
        last = cls;
    }

    jni_util::drop(env, {last, all, values, collection, map_class});

    return false;
}

jobject raw_sprite(JNIEnv* env, jobject stack) {
    if(icon_mid) {
        jobject icon = env->CallObjectMethod(stack, icon_mid);

        return jni_util::clear(env) ? nullptr : icon;
    }

    jobject model = mesher ? env->CallObjectMethod(mesher, model_mid, stack) : nullptr;
    model = jni_util::clear(env) ? nullptr : model;
    jobject sprite = model ? env->CallObjectMethod(model, particle_mid) : nullptr;
    sprite = jni_util::clear(env) ? nullptr : sprite;
    jni_util::drop(env, {model});

    return sprite;
}

void add_placed(JNIEnv* env, jclass holder, const std::vector<class_patch::Instruction>& code, std::vector<jfieldID>& uvs) {
    for(const class_patch::Instruction& ins : code) {
        jfieldID id = ins.op == 0xB5 && ins.desc == "F" ? jni_util::field_id(env, holder, ins.name.c_str(), "F") : nullptr;
        bool fresh = id && uvs.size() < 4 && std::find(uvs.begin(), uvs.end(), id) == uvs.end();

        if(fresh) {
            uvs.push_back(id);
        }
    }
}

std::vector<jfieldID> placed_uvs(JNIEnv* env, jclass holder) {
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    std::vector<jfieldID> uvs;

    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, holder)) {
        if(uvs.empty() && method.sig == kPlaceSig) {
            add_placed(env, holder, class_patch::live_code(jvmti, holder, method.id), uvs);
        }
    }

    return uvs.size() == 4 ? uvs : jni_util::fields_of_type(env, holder, "F");
}

void learn_sprite(JNIEnv* env, jobject sprite) {
    jclass cls = env->GetObjectClass(sprite);
    jclass holder = uv_holder(env, cls);

    if(holder) {
        uv_fids = placed_uvs(env, holder);
        sprite_name_fid = jni_util::field_of_type(env, holder, "Ljava/lang/String;");
        sprite_sig = "L" + jni_util::class_name(jni_util::jvmti(env), holder) + ";";
    }

    jni_util::drop(env, {holder, cls});
}

void find_mesher(JNIEnv* env, jobject minecraft, const std::string& stack_sig) {
    if(icon_mid || !minecraft) {
        return;
    }

    any_child(env, minecraft, game_type, [&](jobject first) {
        return try_mesher(env, first, stack_sig) || any_child(env, first, game_type, [&](jobject second) {
            return try_mesher(env, second, stack_sig);
        });
    });
}

void find_atlases(JNIEnv* env, jobject minecraft) {
    if(!sprite_name_fid || !minecraft) {
        return;
    }

    any_child(env, minecraft, game_type, [&](jobject first) {
        return any_child(env, first, map_type, [&](jobject map) {
            return scan_map(env, map);
        });
    });
}

void resolve_icons(JNIEnv* env, jobject stack) {
    icons_resolved = true;
    jobject minecraft = Game::instance().minecraft();
    jclass stack_class = env->GetObjectClass(stack);
    std::string stack_sig = "L" + jni_util::class_name(jni_util::jvmti(env), stack_class) + ";";
    icon_mid = icon_getter(env, stack_class);
    env->DeleteLocalRef(stack_class);
    find_mesher(env, minecraft, stack_sig);
    jobject sprite = raw_sprite(env, stack);

    if(sprite) {
        learn_sprite(env, sprite);
    }

    find_atlases(env, minecraft);
    jni_util::drop(env, {sprite});
    wraith_log << "[Wraith] Item icons: getter=" << (icon_mid != nullptr) << " model=" << (model_mid != nullptr) << " uvs=" << uv_fids.size()
               << " atlases=" << atlases.size() << std::endl;
}

void read_uv(JNIEnv* env, jobject sprite, float (&uv)[4]) {
    for(int i = 0; i < 4; i++) {
        uv[i] = env->GetFloatField(sprite, uv_fids[i]);
    }
}

jint atlas_of(JNIEnv* env, jobject sprite) {
    jobject name = env->GetObjectField(sprite, sprite_name_fid);
    jint gl = 0;

    for(const Atlas& atlas : atlases) {
        jobject found = !gl && name ? env->CallObjectMethod(atlas.obj, lookup_mid, name) : nullptr;
        gl = !jni_util::clear(env) && found && env->IsSameObject(found, sprite) ? atlas.gl : gl;
        jni_util::drop(env, {found});
    }

    jni_util::drop(env, {name});

    return gl;
}

jobject lookup_sprite(JNIEnv* env, const Atlas& atlas, const char* name) {
    jstring text = env->NewStringUTF(name);
    jobject found = env->CallObjectMethod(atlas.obj, lookup_mid, text);
    bool real = !jni_util::clear(env) && found && !env->IsSameObject(found, atlas.missing);
    jni_util::drop(env, {text});

    if(!real) {
        jni_util::drop(env, {found});

        return nullptr;
    }

    return found;
}

jobject named_sprite(JNIEnv* env, const char* const (&names)[2]) {
    for(const Atlas& atlas : atlases) {
        jobject found = lookup_sprite(env, atlas, names[0]);
        found = found ? found : lookup_sprite(env, atlas, names[1]);

        if(found) {
            return found;
        }
    }

    return nullptr;
}

bool place_sprite(JNIEnv* env, jobject sprite, float (&uv)[4], jint& gl) {
    if(!sprite) {
        return false;
    }

    gl = atlas_of(env, sprite);
    read_uv(env, sprite, uv);

    return gl > 0;
}

Icon build_icon(JNIEnv* env, jobject stack, const player::StackInfo& info) {
    Icon icon;
    bool potion = info.id == kPotion;
    jobject sprite = potion ? named_sprite(env, (info.damage & kSplash) ? kSplashNames : kBottleNames) : raw_sprite(env, stack);
    jobject over = potion ? named_sprite(env, kOverlayNames) : nullptr;
    jint over_gl = 0;
    icon.valid = place_sprite(env, sprite, icon.uv, icon.gl);
    icon.overlay = place_sprite(env, over, icon.over_uv, over_gl) && over_gl == icon.gl;
    icon.cube = info.id > 0 && info.id < 256;
    icon.tint = kPotionColors[info.damage & 15];
    jni_util::drop(env, {over, sprite});

    return icon;
}

ImTextureID texture_of(jint gl) {
    return reinterpret_cast<ImTextureID>(static_cast<intptr_t>(gl));
}

void draw_cube(ImDrawList* draw_list, const Icon& icon, ImVec2 pos, float size, float fade) {
    ImVec2 center(std::round(pos.x + size * 0.5f), std::round(pos.y + size * 0.5f));
    float inset_u = (icon.uv[1] - icon.uv[0]) * kTextureInset;
    float inset_v = (icon.uv[3] - icon.uv[2]) * kTextureInset;
    ImVec2 low(icon.uv[0] + inset_u, icon.uv[2] + inset_v);
    ImVec2 high(icon.uv[1] - inset_u, icon.uv[3] - inset_v);
    ImVec2 uv[4] = {low, {high.x, low.y}, high, {low.x, high.y}};

    for(const Face& face : kCube) {
        ImVec2 pts[4];

        for(int i = 0; i < 4; i++) {
            pts[i] = ImVec2(center.x + face.pts[i * 2] * size, center.y + face.pts[i * 2 + 1] * size);
        }

        ImU32 shade = with_alpha(IM_COL32(face.shade, face.shade, face.shade, 255), fade);
        draw_list->AddImageQuad(texture_of(icon.gl), pts[0], pts[1], pts[2], pts[3], uv[0], uv[1], uv[2], uv[3], shade);
    }
}

bool usable() {
    return lookup_mid && gl_fid && !atlases.empty() && uv_fids.size() >= 4;
}
}

bool learned() {
    return icons_resolved;
}

void learn(JNIEnv* env, jobject stack) {
    if(!icons_resolved && stack) {
        resolve_icons(env, stack);
    }
}

Icon for_stack(JNIEnv* env, jobject stack, const player::StackInfo& info) {
    learn(env, stack);

    if(!usable()) {
        return {};
    }

    int64_t key = (static_cast<int64_t>(info.id) << 32) | static_cast<uint32_t>(info.max_damage > 0 ? 0 : info.damage);
    auto it = icon_cache.find(key);

    if(it != icon_cache.end()) {
        return it->second;
    }

    Icon icon = build_icon(env, stack, info);
    icon_cache[key] = icon;

    return icon;
}

Icon named(JNIEnv* env, const char* const (&names)[2]) {
    if(!usable()) {
        return {};
    }

    auto it = named_cache.find(names[0]);

    if(it != named_cache.end()) {
        return it->second;
    }

    Icon icon;
    jobject sprite = named_sprite(env, names);
    icon.valid = place_sprite(env, sprite, icon.uv, icon.gl);
    named_cache[names[0]] = icon;
    jni_util::drop(env, {sprite});

    return icon;
}

void refresh(JNIEnv* env) {
    if(!gl_fid) {
        return;
    }

    for(Atlas& atlas : atlases) {
        jint gl = env->GetIntField(atlas.obj, gl_fid);

        if(gl != atlas.gl) {
            atlas.gl = gl;
            icon_cache.clear();
            named_cache.clear();
        }
    }
}

void draw(ImDrawList* draw_list, const Icon& icon, ImVec2 pos, float size, float fade) {
    ImVec2 end(pos.x + size, pos.y + size);

    if(icon.cube) {
        draw_cube(draw_list, icon, pos, size, fade);

        return;
    }

    if(icon.overlay) {
        draw_list->AddImage(texture_of(icon.gl), pos, end, ImVec2(icon.over_uv[0], icon.over_uv[2]), ImVec2(icon.over_uv[1], icon.over_uv[3]),
            with_alpha(icon.tint, fade));
    }

    draw_list->AddImage(texture_of(icon.gl), pos, end, ImVec2(icon.uv[0], icon.uv[2]), ImVec2(icon.uv[1], icon.uv[3]), with_alpha(IM_COL32_WHITE, fade));
}
}
