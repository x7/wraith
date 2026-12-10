if(NOT APPLE AND NOT WIN32)
    find_package(X11 REQUIRED)
endif()

add_library(imgui-injector STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
)

target_include_directories(imgui-injector PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)

set(INJECTOR_SOURCES
    main.cpp
    gui/injector_gui.cpp
    platform/status.cpp
)

if(APPLE)
    list(APPEND INJECTOR_SOURCES platform/macos.cpp gui/injector_gui_macos.mm)
    target_sources(imgui-injector PRIVATE ${imgui_SOURCE_DIR}/backends/imgui_impl_osx.mm)
elseif(WIN32)
    list(APPEND INJECTOR_SOURCES platform/windows.cpp gui/injector_gui_windows.cpp)
    target_sources(imgui-injector PRIVATE ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp)
    target_link_libraries(imgui-injector PUBLIC glfw)
else()
    list(APPEND INJECTOR_SOURCES platform/linux.cpp)
endif()
add_executable(wraith-injector ${INJECTOR_SOURCES})

target_include_directories(wraith-injector PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${X11_INCLUDE_DIR}
)

target_link_libraries(wraith-injector PRIVATE
    imgui-injector
    ${CMAKE_DL_LIBS}
    Threads::Threads
    ${X11_LIBRARIES}
)

if(APPLE)
    target_link_libraries(wraith-injector PRIVATE "-framework Cocoa" "-framework OpenGL" "-framework Carbon" "-framework GameController" "-framework Security")
endif()

if(WIN32)
    target_link_libraries(wraith-injector PRIVATE glfw opengl32 user32)
endif()
