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

find_package(JNI QUIET)
if(NOT JNI_FOUND)
    find_path(JNI_MANUAL_INCLUDE jni.h
        PATHS
            /usr/local/include
            "$ENV{JAVA_HOME}/include"
    )
    if(JNI_MANUAL_INCLUDE)
        set(JNI_INCLUDE_DIRS "${JNI_MANUAL_INCLUDE}")
        if(EXISTS "${JNI_MANUAL_INCLUDE}/linux")
            list(APPEND JNI_INCLUDE_DIRS "${JNI_MANUAL_INCLUDE}/linux")
        endif()
    endif()
endif()

set(CLIENT_SOURCES
    entry.cpp
    jni/game.cpp
    jni/mc_mappings.cpp
    jni/jni_util.cpp
    hooks/hook.cpp
    hooks/gl_util.cpp
    hooks/gl_hook.cpp
    hooks/focus.cpp
    gui/gui.cpp
    config/config_manager.cpp
    modules/module.cpp
    modules/combat/left_clicker.cpp
    modules/movement/sprint.cpp
    modules/visuals/gui.cpp
    modules/visuals/notifications.cpp
    input/input.cpp
)

find_package(X11 REQUIRED)

add_library(wraith-client SHARED ${CLIENT_SOURCES})

target_include_directories(wraith-client PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${JNI_INCLUDE_DIRS}
    ${X11_INCLUDE_DIR}
)

target_compile_options(wraith-client PRIVATE -fno-omit-frame-pointer)

target_link_libraries(wraith-client PRIVATE
    imgui
    dl
    pthread
    ${X11_LIBRARIES}
)
