#include "world_render.h"
#include "class_patch.h"
#include "game.h"
#include "jni_util.h"
#include "player.h"
#include "../core/gl.h"
#include "../core/log.h"
#include "../gui/gui.h"

#include <imgui_impl_opengl3.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace wraith::world_render {
namespace {
enum class State {
    Unknown,
    Ready,
    Unavailable
};

struct Gl {
    void (*push_attrib)(unsigned) = nullptr;
    void (*pop_attrib)() = nullptr;
    void (*enable)(unsigned) = nullptr;
    void (*disable)(unsigned) = nullptr;
    void (*begin)(unsigned) = nullptr;
    void (*end)() = nullptr;
    void (*vertex)(double, double, double) = nullptr;
    void (*color)(float, float, float, float) = nullptr;
    void (*line_width)(float) = nullptr;
    void (*blend_func)(unsigned, unsigned) = nullptr;
    void (*get_integer)(unsigned, int*) = nullptr;
    void (*get_float)(unsigned, float*) = nullptr;
    void (*active_texture)(unsigned) = nullptr;
    void (*depth_mask)(unsigned char) = nullptr;
    void (*depth_func)(unsigned) = nullptr;
    void (*depth_range)(double, double) = nullptr;
    void (*color_mask)(unsigned char, unsigned char, unsigned char, unsigned char) = nullptr;
};

enum class DepthPass {
    Color,
    Depth
};

struct Hook {
    jclass cls = nullptr;
    std::string method;
    std::string sig;
    const char* native;
    uint8_t load_partial;
    void* fn;
};

constexpr unsigned kSavedBits = 0x2000 | 0x0004 | 0x0001 | 0x4000 | 0x0100;
constexpr unsigned kDepthTest = 0x0B71;
constexpr unsigned kTexture2d = 0x0DE1;
constexpr unsigned kLines = 0x0001;
constexpr unsigned kLineStrip = 0x0003;
constexpr unsigned kBlend = 0x0BE2;
constexpr unsigned kSrcAlpha = 0x0302;
constexpr unsigned kOneMinusSrcAlpha = 0x0303;
constexpr unsigned kActiveTexture = 0x84E0;
constexpr unsigned kLightmapUnit = 0x84C1;
constexpr unsigned kModelview = 0x0BA6;
constexpr unsigned kProjection = 0x0BA7;
constexpr unsigned kViewport = 0x0BA2;
constexpr unsigned kOffCaps[] = {0x0B50, 0x0B60, 0x0B44, 0x0BC0};
constexpr unsigned kAlways = 0x0207;
constexpr unsigned kLess = 0x0201;
constexpr unsigned kDepthRange = 0x0B70;
constexpr unsigned kDepthWritemask = 0x0B72;
constexpr unsigned kDepthFunc = 0x0B74;
constexpr unsigned kColorWritemask = 0x0C23;
constexpr int kOriginWrites = 3;
const char* kDrawSig = "(Ljava/lang/Object;F)V";
const char* kForgeClient = "net/minecraftforge/client/MinecraftForgeClient";

using ClearFn = void (*)(unsigned);

struct Caps {
    jobject obj = nullptr;
    jfieldID fid = nullptr;
};

constexpr unsigned kColorClear = 0x4000;
constexpr unsigned kDepthClear = 0x0100;
const char* kNativeOwners[] = {"org/lwjgl/opengl/GL11C", "org/lwjgl/opengl/GL11"};

struct Snapshot {
    bool valid = false;
    double cam[3] = {};
    float modelview[16] = {};
    float projection[16] = {};
    int viewport[4] = {};
};

State state = State::Unknown;
bool clear_tried = false;
bool clear_live = false;
bool overlay_drawn = false;
ClearFn real_clear = nullptr;
std::vector<Overlay> overlays;
std::vector<Overlay> top_overlays;
std::vector<FrameStart> frame_starts;
Gl gl;
jvmtiEnv* patcher = nullptr;
jclass helper = nullptr;
jclass forge_client = nullptr;
jmethodID forge_pass = nullptr;
bool visible_live = false;
jmethodID terrain_mid = nullptr;
jfieldID renderer_fid = nullptr;
jfieldID pos_fid[3] = {};
jfieldID prev_fid[3] = {};
jfieldID last_fid[3] = {};
std::string helper_name;
std::string entity_check;
std::vector<std::string> viewer_chain;
std::vector<Draw> listeners;
Snapshot snapshot;
jobject held_viewer = nullptr;
float held_partial = 0.0f;
bool particles_drawn = false;
DepthPass depth_pass = DepthPass::Color;

bool resolve_gl() {
    return load_gl("glPushAttrib", gl.push_attrib) && load_gl("glPopAttrib", gl.pop_attrib) && load_gl("glEnable", gl.enable) &&
           load_gl("glDisable", gl.disable) && load_gl("glBegin", gl.begin) && load_gl("glEnd", gl.end) && load_gl("glVertex3d", gl.vertex) &&
           load_gl("glColor4f", gl.color) && load_gl("glLineWidth", gl.line_width) && load_gl("glBlendFunc", gl.blend_func) &&
           load_gl("glGetIntegerv", gl.get_integer) && load_gl("glGetFloatv", gl.get_float) &&
           load_gl("glActiveTexture", "glActiveTextureARB", gl.active_texture) && load_gl("glDepthMask", gl.depth_mask) &&
           load_gl("glDepthFunc", gl.depth_func) && load_gl("glDepthRange", gl.depth_range) && load_gl("glColorMask", gl.color_mask);
}

void begin(unsigned mode, bool through, float thickness) {
    int unit = 0;
    gl.get_integer(kActiveTexture, &unit);
    gl.push_attrib(kSavedBits);
    gl.active_texture(kLightmapUnit);
    gl.disable(kTexture2d);
    gl.active_texture(static_cast<unsigned>(unit));
    gl.disable(kTexture2d);

    for(unsigned cap : kOffCaps) {
        gl.disable(cap);
    }

    (through ? gl.disable : gl.enable)(kDepthTest);
    gl.depth_mask(0);
    gl.enable(kBlend);
    gl.blend_func(kSrcAlpha, kOneMinusSrcAlpha);
    gl.line_width(thickness);
    gl.begin(mode);
}

void capture(const double* cam) {
    std::copy(cam, cam + 3, snapshot.cam);
    gl.get_float(kModelview, snapshot.modelview);
    gl.get_float(kProjection, snapshot.projection);
    gl.get_integer(kViewport, snapshot.viewport);
    snapshot.valid = snapshot.viewport[2] > 0 && snapshot.viewport[3] > 0;
}

void run(JNIEnv* env, jobject viewer, jfloat partial, bool through) {
    View view{{}, partial, through};

    if(!viewer || !position(env, viewer, partial, view.cam)) {
        return;
    }

    if(through) {
        capture(view.cam);
    }

    for(Draw draw : listeners) {
        draw(env, view);
    }
}

bool forge_later_pass(JNIEnv* env) {
    return forge_pass && env->CallStaticIntMethod(forge_client, forge_pass) > 0;
}

void draw_passes(JNIEnv* env, jobject viewer, jfloat partial) {
    run(env, viewer, partial, true);
    run(env, viewer, partial, false);
}

void JNICALL native_draw_through(JNIEnv* env, jclass, jobject viewer, jfloat partial) {
    if(forge_later_pass(env)) {
        return;
    }

    if(!visible_live) {
        run(env, viewer, partial, true);
        return;
    }

    jni_util::drop_global(env, {held_viewer});
    held_viewer = env->NewGlobalRef(viewer);
    held_partial = partial;
}

void JNICALL native_draw_visible(JNIEnv* env, jclass, jobject viewer, jfloat partial) {
    particles_drawn = true;
    draw_passes(env, viewer, partial);
}

void finish_world() {
    float projection[16] = {};
    gl.get_float(kProjection, projection);
    bool perspective = projection[11] != 0.0f;

    if(!perspective) {
        return;
    }

    JNIEnv* env = Game::instance().env();

    if(!particles_drawn) {
        draw_passes(env, held_viewer, held_partial);
    }

    particles_drawn = false;
    jni_util::drop_global(env, {held_viewer});
    held_viewer = nullptr;
}

Hook hooks[] = {
    {nullptr, "", "", "draw_through", 0x25, reinterpret_cast<void*>(native_draw_through)},
    {nullptr, "", "", "draw_visible", 0x24, reinterpret_cast<void*>(native_draw_visible)},
};

std::vector<std::string> distance_fields(const std::vector<class_patch::Instruction>& code, const std::string& owner) {
    std::vector<std::string> names;

    for(size_t i = 0; i + 1 < code.size() && names.size() < 3; i++) {
        bool loads = code[i + 1].op == 0x27 || code[i + 1].op == 0x29 || code[i + 1].op == 0x18;

        if(code[i].op == 0xB4 && code[i].owner == owner && code[i].desc == "D" && loads) {
            names.push_back(code[i].name);
        }
    }

    return names;
}

void collect_after(const std::vector<class_patch::Instruction>& code, const std::string& owner, const std::vector<std::string>& from,
    std::vector<std::string>& after) {
    for(size_t i = 0; i + 2 < code.size(); i++) {
        auto axis = std::find(from.begin(), from.end(), code[i].name);
        size_t next = code[i + 1].op == 0x5D ? i + 2 : i + 1;
        bool pair = code[i].op == 0xB5 && code[i].owner == owner && axis != from.end() && code[next].op == 0xB5 && code[next].owner == owner;

        if(pair && code[next].desc == "D" && after[axis - from.begin()].empty()) {
            after[axis - from.begin()] = code[next].name;
        }
    }
}

std::vector<std::string> chained(jclass entity, const std::vector<std::string>& from) {
    std::string owner = jni_util::class_name(patcher, entity);
    std::vector<std::string> after(3);

    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, entity)) {
        if(!(method.mods & jni_util::kNoBody)) {
            collect_after(class_patch::live_code(patcher, entity, method.id), owner, from, after);
        }
    }

    return after;
}

void learn_fields(JNIEnv* env, jclass entity, const std::vector<std::string>& names, jfieldID out[3]) {
    for(int k = 0; k < 3; k++) {
        out[k] = names[k].empty() ? nullptr : jni_util::field_id(env, entity, names[k].c_str(), "D");
    }
}

bool all_found(const jfieldID* ids) {
    return std::all_of(ids, ids + 3, [](jfieldID id) {
        return id != nullptr;
    });
}

bool learn_positions(JNIEnv* env, jclass entity) {
    std::string owner = jni_util::class_name(patcher, entity);
    std::vector<jni_util::MethodInfo> methods = jni_util::methods_of(patcher, entity);
    std::vector<std::string> pos;

    for(const jni_util::MethodInfo& method : methods) {
        if(pos.size() != 3 && method.sig == "(DDD)D" && !(method.mods & jni_util::kNoBody)) {
            pos = distance_fields(class_patch::live_code(patcher, entity, method.id), owner);
        }
    }

    if(pos.size() != 3) {
        return false;
    }

    std::vector<std::string> prev = chained(entity, pos);
    learn_fields(env, entity, pos, pos_fid);
    learn_fields(env, entity, prev, prev_fid);
    learn_fields(env, entity, chained(entity, prev), last_fid);

    return all_found(pos_fid) && all_found(prev_fid);
}

bool entity_pass_sig(const std::string& sig) {
    size_t split = sig.find(';');
    bool shaped = sig.rfind("(L", 0) == 0 && sig.size() > 6 && sig.compare(sig.size() - 4, 4, ";F)V") == 0 &&
                  std::count(sig.begin(), sig.end(), ';') == 2;

    return shaped && std::find(viewer_chain.begin(), viewer_chain.end(), sig.substr(2, split - 2)) != viewer_chain.end();
}

bool particle_pass_sig(const std::string& sig) {
    bool shaped = sig.rfind("(L", 0) == 0 && sig.size() > 6 && sig.compare(sig.size() - 4, 4, ";F)V") == 0 &&
                  std::count(sig.begin(), sig.end(), ';') == 1;

    return shaped && std::find(viewer_chain.begin(), viewer_chain.end(), sig.substr(2, sig.size() - 6)) != viewer_chain.end();
}

bool checks_entities(const std::vector<class_patch::Instruction>& code) {
    return std::any_of(code.begin(), code.end(), [](const class_patch::Instruction& ins) {
        return ins.op >= 0xB6 && ins.op <= 0xB9 && ins.desc == entity_check;
    });
}

bool sets_view_origin(const std::vector<class_patch::Instruction>& code) {
    auto writes = std::count_if(code.begin(), code.end(), [](const class_patch::Instruction& ins) {
        return ins.op == 0xB3 && ins.desc == "D";
    });

    return writes >= kOriginWrites;
}

bool learn_hook(JNIEnv* env, Hook& hook, bool (*sig_ok)(const std::string&), class_patch::CodeCheck code_ok) {
    class_patch::FoundMethod found = class_patch::find_minecraft_method(env, patcher, sig_ok, code_ok);

    if(!found.cls) {
        return false;
    }

    hook.cls = static_cast<jclass>(env->NewGlobalRef(found.cls));
    hook.method = found.name;
    hook.sig = found.sig;
    env->DeleteLocalRef(found.cls);

    return true;
}

bool find_hooks(JNIEnv* env, jobject player) {
    jclass cls = env->GetObjectClass(player);
    jclass base = jni_util::base_class(env, player);
    viewer_chain = jni_util::class_chain(env, cls);
    entity_check = "(L" + jni_util::class_name(patcher, base) + ";F)Z";
    jni_util::drop(env, {cls, base});
    learn_hook(env, hooks[1], particle_pass_sig, sets_view_origin);

    return learn_hook(env, hooks[0], entity_pass_sig, checks_entities);
}

void learn_forge(JNIEnv* env) {
    jclass cls = jni_util::load_class(env, hooks[0].cls, kForgeClient);
    jmethodID pass = cls ? env->GetStaticMethodID(cls, "getRenderPass", "()I") : nullptr;
    forge_pass = jni_util::clear(env) ? nullptr : pass;
    forge_client = forge_pass ? static_cast<jclass>(env->NewGlobalRef(cls)) : nullptr;
    jni_util::drop(env, {cls});
}

bool marks_terrain(const std::vector<class_patch::Instruction>& code) {
    return code.size() == 4 && code[0].op == 0x2A && code[1].op == 0x04 && code[2].op == 0xB5 && code[2].desc == "Z";
}

void learn_terrain(JNIEnv* env) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, hooks[0].cls)) {
        bool shaped = method.sig == "()V" && !(method.mods & jni_util::kNoBody);

        if(shaped && marks_terrain(class_patch::live_code(patcher, hooks[0].cls, method.id))) {
            terrain_mid = method.id;
        }
    }

    jclass game_class = env->GetObjectClass(Game::instance().minecraft());
    renderer_fid = jni_util::field_of_type(env, game_class, "L" + jni_util::class_name(patcher, hooks[0].cls) + ";");
    env->DeleteLocalRef(game_class);
}

bool define_helper(JNIEnv* env) {
    helper_name = jni_util::class_name(patcher, hooks[0].cls) + "$WorldRender";
    helper = class_patch::native_helper(env, hooks[0].cls, helper_name, {
        {hooks[0].native, kDrawSig, hooks[0].fn},
        {hooks[1].native, kDrawSig, hooks[1].fn},
    });

    return helper != nullptr;
}

std::vector<unsigned char> patch_hook(const unsigned char* data, size_t length, const Hook& hook) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, hook.method, hook.sig, info);

    if(!code_pos) {
        return {};
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t draw_ref = pool.method_ref(pool.class_ref(helper_name), hook.native, kDrawSig);
    std::vector<uint8_t> prefix = {
        0x2B,
        hook.load_partial,
        0xB8, static_cast<uint8_t>(draw_ref >> 8), static_cast<uint8_t>(draw_ref),
    };

    return class_patch::insert_prefix(data, length, info, code_pos, pool, prefix, 2);
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(!redefined || !helper) {
        return;
    }

    for(const Hook& hook : hooks) {
        if(hook.cls && env->IsSameObject(redefined, hook.cls)) {
            class_patch::hand_back(jvmti, patch_hook(data, static_cast<size_t>(length), hook), new_length, new_data);

            return;
        }
    }
}

bool hook_clear(JNIEnv* env);

bool setup(JNIEnv* env, jobject player) {
    patcher = class_patch::create(env, on_class_file);

    if(!patcher || !resolve_gl()) {
        wraith_log << "[Wraith] World render: OpenGL not found" << std::endl;

        return false;
    }

    jclass entity = jni_util::base_class(env, player);
    bool positions = learn_positions(env, entity);
    env->DeleteLocalRef(entity);

    if(!positions || !find_hooks(env, player) || !define_helper(env)) {
        wraith_log << "[Wraith] World render: positions=" << positions << " render pass=" << (hooks[0].cls != nullptr) << std::endl;

        return false;
    }

    learn_forge(env);
    learn_terrain(env);
    bool ok = class_patch::retransform(env, patcher, hooks[0].cls);
    bool visible = hooks[1].cls && class_patch::retransform(env, patcher, hooks[1].cls);
    visible_live = ok && visible;
    hook_clear(env);
    wraith_log << "[Wraith] World render: patched " << helper_name << " visible pass=" << visible << " forge=" << (forge_pass != nullptr) << " ok=" << ok << std::endl;

    return ok;
}

bool start(JNIEnv* env) {
    if(state != State::Unknown) {
        return state == State::Ready;
    }

    jobject player = Game::instance().local_player(env);

    if(!player) {
        return false;
    }

    state = setup(env, player) ? State::Ready : State::Unavailable;
    env->DeleteLocalRef(player);

    return state == State::Ready;
}

bool imgui_ready() {
    return ImGui::GetCurrentContext() && ImGui::GetIO().BackendRendererUserData && ImGui::GetIO().Fonts->IsBuilt();
}

void render_list(const std::vector<Overlay>& fns, const std::vector<DepthPass>& passes) {
    ImDrawList list(ImGui::GetDrawListSharedData());
    list._ResetForNewFrame();
    list.PushClipRectFullScreen();
    list.PushTextureID(ImGui::GetIO().Fonts->TexID);

    for(Overlay fn : fns) {
        fn(&list);
    }

    list.PopTextureID();
    list.PopClipRect();
    list._PopUnusedDrawCmd();

    if(list.CmdBuffer.empty()) {
        return;
    }

    ImDrawData data;
    data.Valid = true;
    data.DisplayPos = ImGui::GetMainViewport()->Pos;
    data.DisplaySize = ImGui::GetMainViewport()->Size;
    data.FramebufferScale = ImGui::GetIO().DisplayFramebufferScale;
    data.AddDrawList(&list);

    for(DepthPass pass : passes) {
        depth_pass = pass;
        ImGui_ImplOpenGL3_RenderDrawData(&data);
    }
}

void apply_depth(const ImDrawList*, const ImDrawCmd* cmd) {
    float depth = 0.0f;
    std::memcpy(&depth, &cmd->UserCallbackData, sizeof(depth));
    unsigned char color = depth_pass == DepthPass::Color ? 1 : 0;
    gl.enable(kDepthTest);
    gl.depth_func(color ? kAlways : kLess);
    gl.depth_mask(color ? 0 : 1);
    gl.color_mask(color, color, color, color);
    gl.depth_range(depth, depth);
}

void hooked_clear(unsigned mask) {
    bool depth_only = (mask & kDepthClear) && !(mask & kColorClear);
    overlay_drawn = (mask & kColorClear) ? false : overlay_drawn;
    JNIEnv* env = (mask & kColorClear) && !frame_starts.empty() ? Game::instance().env() : nullptr;

    for(FrameStart fn : env ? frame_starts : std::vector<FrameStart>()) {
        fn(env);
    }

    if(depth_only && held_viewer) {
        finish_world();
    }

    bool any = !overlays.empty() || !top_overlays.empty();

    if(depth_only && !overlay_drawn && any && imgui_ready()) {
        std::vector<Overlay> ordered = overlays;
        ordered.insert(ordered.end(), top_overlays.begin(), top_overlays.end());
        overlay_drawn = true;
        render_list(ordered, {DepthPass::Color});
    }

    real_clear(mask);
}

void JNICALL native_clear(JNIEnv*, jclass, jint mask) {
    hooked_clear(static_cast<unsigned>(mask));
}

jclass lwjgl_class(JNIEnv* env, const char* name) {
    jobject minecraft = Game::instance().minecraft();
    jclass anchor = minecraft ? env->GetObjectClass(minecraft) : nullptr;
    jclass cls = anchor ? jni_util::load_class(env, anchor, name) : nullptr;
    jni_util::drop(env, {anchor});

    return cls;
}

Caps find_caps(JNIEnv* env, const char* holder_name, const char* getter_sig) {
    jclass holder = lwjgl_class(env, holder_name);
    jmethodID getter = holder ? env->GetStaticMethodID(holder, "getCapabilities", getter_sig) : nullptr;
    jobject obj = !jni_util::clear(env) && getter ? env->CallStaticObjectMethod(holder, getter) : nullptr;
    obj = jni_util::clear(env) ? nullptr : obj;
    jclass caps_class = obj ? env->GetObjectClass(obj) : nullptr;
    Caps caps = {obj, caps_class ? jni_util::field_id(env, caps_class, "glClear", "J") : nullptr};
    jni_util::drop(env, {caps_class, holder});
    real_clear = caps.fid ? reinterpret_cast<ClearFn>(env->GetLongField(caps.obj, caps.fid)) : nullptr;

    return caps;
}

bool is_native_clear(JNIEnv* env, jclass cls) {
    jmethodID mid = env->GetStaticMethodID(cls, "glClear", "(I)V");
    jboolean native = JNI_FALSE;

    return !jni_util::clear(env) && mid && jni_util::jvmti(env)->IsMethodNative(mid, &native) == JVMTI_ERROR_NONE && native;
}

bool rebind_clear(JNIEnv* env) {
    JNINativeMethod method{const_cast<char*>("glClear"), const_cast<char*>("(I)V"), reinterpret_cast<void*>(native_clear)};

    for(const char* name : kNativeOwners) {
        jclass owner = lwjgl_class(env, name);
        bool ok = owner && is_native_clear(env, owner) && env->RegisterNatives(owner, &method, 1) == JNI_OK;
        ok = !jni_util::clear(env) && ok;
        jni_util::drop(env, {owner});

        if(ok) {
            return true;
        }
    }

    return false;
}

bool swap_caps(JNIEnv* env, const Caps& caps) {
    if(real_clear) {
        env->SetLongField(caps.obj, caps.fid, reinterpret_cast<jlong>(&hooked_clear));
    }

    return real_clear != nullptr;
}

bool hook_lwjgl3(JNIEnv* env) {
    Caps caps = find_caps(env, "org/lwjgl/opengl/GL", "()Lorg/lwjgl/opengl/GLCapabilities;");
    bool ok = real_clear && (rebind_clear(env) || swap_caps(env, caps));
    jni_util::drop(env, {caps.obj});

    return ok;
}

bool hook_lwjgl2(JNIEnv* env) {
    Caps caps = find_caps(env, "org/lwjgl/opengl/GLContext", "()Lorg/lwjgl/opengl/ContextCapabilities;");
    bool ok = swap_caps(env, caps);
    jni_util::drop(env, {caps.obj});

    return ok;
}

bool hook_clear(JNIEnv* env) {
    if(!clear_tried) {
        clear_tried = true;
        clear_live = hook_lwjgl3(env) || hook_lwjgl2(env);
        wraith_log << "[Wraith] Overlay pass: glClear " << (clear_live ? "hooked" : "not found") << std::endl;
    }

    return clear_live;
}
}

bool overlay(JNIEnv* env, Overlay fn, bool on_top) {
    std::vector<Overlay>& list = on_top ? top_overlays : overlays;

    if(std::find(list.begin(), list.end(), fn) == list.end()) {
        list.push_back(fn);
    }

    return hook_clear(env);
}

bool frame_start(JNIEnv* env, FrameStart fn) {
    if(std::find(frame_starts.begin(), frame_starts.end(), fn) == frame_starts.end()) {
        frame_starts.push_back(fn);
    }

    return hook_clear(env);
}

bool hud_covered(JNIEnv* env) {
    jobject screen = Game::instance().current_screen(env);
    bool covered = screen && !Gui::instance().is_visible();
    jni_util::drop(env, {screen});

    return covered;
}

void refresh_terrain(JNIEnv* env) {
    jobject renderer = terrain_mid && renderer_fid ? env->GetObjectField(Game::instance().minecraft(), renderer_fid) : nullptr;

    if(renderer) {
        env->CallVoidMethod(renderer, terrain_mid);
        jni_util::clear(env);
    }

    jni_util::drop(env, {renderer});
}

bool ready(JNIEnv* env, Draw draw) {
    if(std::find(listeners.begin(), listeners.end(), draw) == listeners.end()) {
        listeners.push_back(draw);
    }

    return start(env);
}

bool prepare(JNIEnv* env) {
    return start(env);
}

bool position(JNIEnv* env, jobject entity, float partial, double out[3]) {
    if(!pos_fid[0] || !entity) {
        return false;
    }

    for(int k = 0; k < 3; k++) {
        double prev = env->GetDoubleField(entity, prev_fid[k]);
        out[k] = prev + (env->GetDoubleField(entity, pos_fid[k]) - prev) * partial;
    }

    return true;
}

void place(JNIEnv* env, jobject entity, const double pos[3]) {
    const jfieldID* groups[] = {pos_fid, prev_fid, last_fid};

    for(const jfieldID* fids : groups) {
        for(int k = 0; k < 3 && fids[k]; k++) {
            env->SetDoubleField(entity, fids[k], pos[k]);
        }
    }
}

bool shown_bounds(JNIEnv* env, jobject entity, float partial, double min[3], double max[3]) {
    double now[3];
    double pos[3];

    if(!player::bounds(env, entity, min, max) || !position(env, entity, partial, pos) || !position(env, entity, 1.0f, now)) {
        return false;
    }

    for(int k = 0; k < 3; k++) {
        min[k] += pos[k] - now[k];
        max[k] += pos[k] - now[k];
    }

    return true;
}

bool project(const double point[3], float& x, float& y, float* depth) {
    if(!snapshot.valid) {
        return false;
    }

    float rel[4] = {
        static_cast<float>(point[0] - snapshot.cam[0]),
        static_cast<float>(point[1] - snapshot.cam[1]),
        static_cast<float>(point[2] - snapshot.cam[2]),
        1.0f,
    };
    float eye[4] = {};
    float clip[4] = {};

    for(int row = 0; row < 4; row++) {
        for(int col = 0; col < 4; col++) {
            eye[row] += snapshot.modelview[col * 4 + row] * rel[col];
        }
    }

    for(int row = 0; row < 4; row++) {
        for(int col = 0; col < 4; col++) {
            clip[row] += snapshot.projection[col * 4 + row] * eye[col];
        }
    }

    if(clip[3] < 0.01f) {
        return false;
    }

    x = (clip[0] / clip[3] * 0.5f + 0.5f);
    y = 1.0f - (clip[1] / clip[3] * 0.5f + 0.5f);

    if(depth) {
        *depth = std::clamp(clip[2] / clip[3] * 0.5f + 0.5f, 0.0f, 1.0f);
    }

    return true;
}

void set_depth(ImDrawList* draw_list, float depth) {
    void* data = nullptr;
    std::memcpy(&data, &depth, sizeof(depth));
    draw_list->AddCallback(apply_depth, data);
}

bool draw_in_world(Overlay fn) {
    if(!imgui_ready()) {
        return false;
    }

    int func = 0;
    int mask = 0;
    int colors[4] = {};
    float range[2] = {};
    gl.get_integer(kDepthFunc, &func);
    gl.get_integer(kDepthWritemask, &mask);
    gl.get_integer(kColorWritemask, colors);
    gl.get_float(kDepthRange, range);
    render_list({fn}, {DepthPass::Color, DepthPass::Depth});
    gl.depth_func(static_cast<unsigned>(func));
    gl.depth_mask(static_cast<unsigned char>(mask));
    gl.color_mask(colors[0], colors[1], colors[2], colors[3]);
    gl.depth_range(range[0], range[1]);

    return true;
}

bool eye(double out[3]) {
    if(!snapshot.valid) {
        return false;
    }

    const float* m = snapshot.modelview;

    for(int k = 0; k < 3; k++) {
        out[k] = snapshot.cam[k] - (m[k * 4] * m[12] + m[k * 4 + 1] * m[13] + m[k * 4 + 2] * m[14]);
    }

    return true;
}

bool modelview(float out[16]) {
    if(!snapshot.valid) {
        return false;
    }

    std::copy(snapshot.modelview, snapshot.modelview + 16, out);

    return true;
}

float tan_half_fov() {
    float focal = snapshot.projection[5];

    return focal > 0.05f ? 1.0f / focal : 0.7f;
}

void begin_lines(bool through, float thickness) {
    begin(kLines, through, thickness);
}

void begin_strip(bool through, float thickness) {
    begin(kLineStrip, through, thickness);
}

void end_lines() {
    gl.end();
    gl.pop_attrib();
}

void color(const float rgb[3], float alpha) {
    gl.color(rgb[0], rgb[1], rgb[2], alpha);
}

void vertex(double x, double y, double z) {
    gl.vertex(x, y, z);
}

void box(const double min[3], const double max[3]) {
    double corners[8][3];

    for(int i = 0; i < 8; i++) {
        corners[i][0] = (i & 1) ? max[0] : min[0];
        corners[i][1] = (i & 2) ? max[1] : min[1];
        corners[i][2] = (i & 4) ? max[2] : min[2];
    }

    for(const auto& edge : kBoxEdges) {
        gl.vertex(corners[edge[0]][0], corners[edge[0]][1], corners[edge[0]][2]);
        gl.vertex(corners[edge[1]][0], corners[edge[1]][1], corners[edge[1]][2]);
    }
}
}
