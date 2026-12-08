find_package(X11 REQUIRED)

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
    platform/linux.cpp
)

add_executable(wraith-injector ${INJECTOR_SOURCES})

target_include_directories(wraith-injector PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${X11_INCLUDE_DIR}
)

target_link_libraries(wraith-injector PRIVATE
    imgui-injector
    dl
    ${X11_LIBRARIES}
)
