add_library(IxionEditorCore STATIC
    src/ProjectManifest.cpp
    src/ModuleAuditor.cpp
    src/PlaySessionController.cpp
    src/ExportPipeline.cpp
)

add_library(Ixion::EditorCore ALIAS IxionEditorCore)

target_include_directories(IxionEditorCore PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(IxionEditorCore
    PUBLIC
        Ixion::Engine
        Ixion::Render
        Ixion::Platform
    PRIVATE
        IxionBuildOptions
)

if (IXION_ENABLE_VULKAN AND NOT IXION_HEADLESS_ONLY)
    find_program(IXION_EDITOR_GLSLC_EXECUTABLE glslc HINTS "$ENV{VULKAN_SDK}/Bin")
    if (NOT IXION_EDITOR_GLSLC_EXECUTABLE)
        message(FATAL_ERROR "glslc not found for IxionEditorShaders. Ensure LunarG Vulkan SDK is installed and VULKAN_SDK is set.")
    endif()

    set(IXION_EDITOR_SHADER_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/Shaders"
        CACHE INTERNAL "Compiled Ixion::EditorUI SPIR-V shader output directory")
    file(MAKE_DIRECTORY "${IXION_EDITOR_SHADER_OUT_DIR}")

    set(IXION_IMGUI_VERT_SPV "${IXION_EDITOR_SHADER_OUT_DIR}/imgui.vert.spv")
    set(IXION_IMGUI_FRAG_SPV "${IXION_EDITOR_SHADER_OUT_DIR}/imgui.frag.spv")

    add_custom_command(
        OUTPUT "${IXION_IMGUI_VERT_SPV}"
        COMMAND "${IXION_EDITOR_GLSLC_EXECUTABLE}" --target-env=vulkan1.3
                "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/imgui.vert"
                -o "${IXION_IMGUI_VERT_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/imgui.vert"
        COMMENT "Compiling Editor/Shaders/imgui.vert to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_IMGUI_FRAG_SPV}"
        COMMAND "${IXION_EDITOR_GLSLC_EXECUTABLE}" --target-env=vulkan1.3
                "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/imgui.frag"
                -o "${IXION_IMGUI_FRAG_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/imgui.frag"
        COMMENT "Compiling Editor/Shaders/imgui.frag to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_target(IxionEditorShaders
        DEPENDS
            "${IXION_IMGUI_VERT_SPV}"
            "${IXION_IMGUI_FRAG_SPV}"
    )
endif()

add_library(IxionEditorUI STATIC
    src/ImGuiPlatformBridge.cpp
    src/ImGuiRhiRenderer.cpp
)

add_library(Ixion::EditorUI ALIAS IxionEditorUI)

target_include_directories(IxionEditorUI PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(IxionEditorUI
    PUBLIC
        Ixion::EditorCore
        Ixion::ImGui
        Ixion::Platform
        Ixion::RHI
        Ixion::Render
    PRIVATE
        IxionBuildOptions
)

if (TARGET IxionEditorShaders)
    add_dependencies(IxionEditorUI IxionEditorShaders)
endif()

if (IXION_ENABLE_VULKAN AND NOT IXION_HEADLESS_ONLY)
    add_executable(IxionEditor
        src/EditorApp.h
        src/EditorApp.cpp
        src/main.cpp
    )

    add_dependencies(IxionEditor IxionEditorShaders IxionRenderShaders IxionRuntime)

    target_link_libraries(IxionEditor
        PRIVATE
            Ixion::EditorUI
            IxionBuildOptions
    )

    target_compile_definitions(IxionEditor PRIVATE
        IXION_RENDER_SHADER_DIR="${IXION_RENDER_SHADER_OUT_DIR}"
        IXION_EDITOR_SHADER_DIR="${IXION_EDITOR_SHADER_OUT_DIR}"
        IXION_RUNTIME_EXECUTABLE_PATH="$<TARGET_FILE:IxionRuntime>"
        IXION_REPO_ROOT_DIR="${CMAKE_SOURCE_DIR}"
    )

    if (IXION_BUILD_ASSET_BAKER AND NOT IXION_HEADLESS_ONLY)
        add_dependencies(IxionEditor IxionAssetBaker)
        target_compile_definitions(IxionEditor PRIVATE
            IXION_ASSET_BAKER_EXECUTABLE_PATH="$<TARGET_FILE:IxionAssetBaker>"
        )
    else()
        target_compile_definitions(IxionEditor PRIVATE
            IXION_ASSET_BAKER_EXECUTABLE_PATH=""
        )
    endif()
endif()
