add_library(IxionImGui STATIC
    imgui.cpp
    imgui_draw.cpp
    imgui_tables.cpp
    imgui_widgets.cpp
    imgui_demo.cpp
)

add_library(Ixion::ImGui ALIAS IxionImGui)

target_include_directories(IxionImGui SYSTEM PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

if (MSVC)
    target_compile_options(IxionImGui PRIVATE /W0)
else()
    target_compile_options(IxionImGui PRIVATE -w)
endif()
