add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
)

target_include_directories(imgui PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)

set_target_properties(imgui PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(APPLE AND NOT DEFINED ENV{JAVA_HOME})
    execute_process(COMMAND /usr/libexec/java_home
        OUTPUT_VARIABLE JAVA_HOME OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET)
endif()
find_package(JNI QUIET)
if(NOT JNI_FOUND)
    find_path(JNI_MANUAL_INCLUDE jni.h
        PATHS
            /usr/local/include
            "$ENV{JAVA_HOME}/include"
            "${JAVA_HOME}/include"
    )
    if(JNI_MANUAL_INCLUDE)
        set(JNI_INCLUDE_DIRS "${JNI_MANUAL_INCLUDE}")
        if(APPLE AND EXISTS "${JNI_MANUAL_INCLUDE}/darwin")
            list(APPEND JNI_INCLUDE_DIRS "${JNI_MANUAL_INCLUDE}/darwin")
        elseif(WIN32 AND EXISTS "${JNI_MANUAL_INCLUDE}/win32")
            list(APPEND JNI_INCLUDE_DIRS "${JNI_MANUAL_INCLUDE}/win32")
        elseif(EXISTS "${JNI_MANUAL_INCLUDE}/linux")
            list(APPEND JNI_INCLUDE_DIRS "${JNI_MANUAL_INCLUDE}/linux")
        endif()
    endif()
endif()

set(CLIENT_SOURCES
    entry.cpp
    audio/click_sound.cpp
    jni/game.cpp
    jni/mc_mappings.cpp
    jni/item_icons.cpp
    jni/chunks.cpp
    jni/attack.cpp
    jni/swing.cpp
    jni/jni_util.cpp
    jni/packet_hold.cpp
    jni/camera_split.cpp
    jni/class_patch.cpp
    jni/mouse_over_patch.cpp
    jni/move_input.cpp
    jni/own_sprint.cpp
    jni/sprint_zoom.cpp
    jni/click_lock.cpp
    jni/inventory.cpp
    jni/player.cpp
    jni/tab_list.cpp
    jni/world_render.cpp
    hooks/hook.cpp
    hooks/gl_util.cpp
    hooks/gl_hook.cpp
    hooks/focus.cpp
    config/config_manager.cpp
    modules/model_yaw.cpp
    modules/module.cpp
    modules/rotation.cpp
    modules/combat/aim_assist.cpp
    modules/combat/auto_weapon.cpp
    modules/combat/enemies.cpp
    modules/combat/hit_select.cpp
    modules/combat/hitboxes.cpp
    modules/combat/lag_range.cpp
    modules/combat/left_clicker.cpp
    modules/combat/piercing.cpp
    modules/combat/reach.cpp
    modules/combat/right_clicker.cpp
    modules/combat/sprint_reset.cpp
    modules/combat/knockback_displacement.cpp
    modules/combat/knockback_delay.cpp
    modules/combat/velocity.cpp
    modules/combat/weapons.cpp
    modules/movement/edge.cpp
    modules/movement/fast_accel.cpp
    modules/movement/instant_stop.cpp
    modules/movement/inventory_walk.cpp
    modules/movement/keep_sprint.cpp
    modules/movement/no_jump_delay.cpp
    modules/movement/no_slow.cpp
    modules/movement/null_move.cpp
    modules/movement/safe_walk.cpp
    modules/movement/sprint.cpp
    modules/utility/auto_rod.cpp
    modules/utility/anti_bot.cpp
    modules/utility/auto_tool.cpp
    modules/utility/blink.cpp
    modules/utility/block_in.cpp
    modules/utility/bridge_assist.cpp
    modules/utility/chest_stealer.cpp
    modules/utility/clutch.cpp
    modules/utility/fake_lag.cpp
    modules/utility/fast_mine.cpp
    modules/utility/fast_place.cpp
    modules/utility/friends.cpp
    modules/utility/ghost_hand.cpp
    modules/utility/inventory_manager.cpp
    modules/utility/item_use_fix.cpp
    modules/utility/items.cpp
    modules/utility/mouse_delay_fix.cpp
    modules/utility/no_hit_delay.cpp
    modules/utility/no_use_delay.cpp
    modules/utility/ping_fix.cpp
    modules/utility/placing.cpp
    modules/utility/timer.cpp
    modules/visuals/anti_debuff.cpp
    modules/visuals/bedplates.cpp
    modules/visuals/block_esp.cpp
    modules/visuals/chest_esp.cpp
    modules/visuals/esp_box.cpp
    modules/visuals/trajectories.cpp
    modules/visuals/nametags.cpp
    modules/visuals/chams.cpp
    modules/visuals/freecam.cpp
    modules/visuals/freelook.cpp
    modules/visuals/gui.cpp
    modules/visuals/indicators.cpp
    modules/visuals/item_esp.cpp
    modules/visuals/module_list.cpp
    modules/visuals/no_hurt_cam.cpp
    modules/visuals/notifications.cpp
    modules/visuals/player_esp.cpp
    modules/visuals/pointers.cpp
    modules/visuals/tracers.cpp
    input/input.cpp
)

if(APPLE)
    list(REMOVE_ITEM CLIENT_SOURCES hooks/hook.cpp hooks/focus.cpp)
    list(APPEND CLIENT_SOURCES platform/macos.mm)
    set_source_files_properties(hooks/gl_hook.cpp PROPERTIES LANGUAGE OBJCXX)
elseif(WIN32)
    list(REMOVE_ITEM CLIENT_SOURCES hooks/hook.cpp hooks/focus.cpp)
    list(APPEND CLIENT_SOURCES platform/windows.cpp platform/windows_hook.cpp)
else()
    find_package(X11 REQUIRED)
endif()

add_library(wraith-client SHARED ${CLIENT_SOURCES})

target_include_directories(wraith-client PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${JNI_INCLUDE_DIRS}
    ${X11_INCLUDE_DIR}
    ${miniaudio_SOURCE_DIR}
)

if(MSVC)
    target_compile_options(wraith-client PRIVATE /Oy-)
else()
    target_compile_options(wraith-client PRIVATE -fno-omit-frame-pointer)
endif()
if(WIN32)
    target_link_libraries(wraith-client PRIVATE minhook opengl32 user32 shell32 ole32)
endif()

target_link_libraries(wraith-client PRIVATE
    imgui
    ${CMAKE_DL_LIBS}
    Threads::Threads
    ${X11_LIBRARIES}
)

if(APPLE)
    target_sources(imgui PRIVATE ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl2.cpp)
    target_link_libraries(wraith-client PRIVATE "-framework Cocoa" "-framework OpenGL" "-framework CoreAudio" "-framework AudioToolbox")
    target_compile_definitions(imgui PRIVATE GL_SILENCE_DEPRECATION)
endif()
if(NOT JNI_INCLUDE_DIRS)
    message(FATAL_ERROR "JNI headers not found. Set JAVA_HOME to a JDK.")
endif()
