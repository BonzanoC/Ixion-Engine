find_package(Threads REQUIRED)

add_executable(IxionMemoryTests
    Unit/MemoryTests.cpp
)
target_link_libraries(IxionMemoryTests PRIVATE Ixion::Core IxionBuildOptions)
add_test(NAME IxionMemoryTests COMMAND IxionMemoryTests)

add_executable(IxionMathTests
    Unit/MathTests.cpp
)
target_link_libraries(IxionMathTests PRIVATE Ixion::Core IxionBuildOptions)
add_test(NAME IxionMathTests COMMAND IxionMathTests)

add_executable(IxionPlatformTests
    Unit/PlatformTests.cpp
)
target_link_libraries(IxionPlatformTests PRIVATE Ixion::Platform IxionBuildOptions)
add_test(NAME IxionPlatformTests COMMAND IxionPlatformTests)

add_executable(IxionCapabilitiesTests
    Unit/CapabilitiesTests.cpp
)
target_link_libraries(IxionCapabilitiesTests PRIVATE Ixion::Core IxionBuildOptions)
add_test(NAME IxionCapabilitiesTests COMMAND IxionCapabilitiesTests)

add_executable(IxionConcurrencyTests
    Unit/ConcurrencyTests.cpp
)
target_link_libraries(IxionConcurrencyTests PRIVATE Ixion::Core Threads::Threads IxionBuildOptions)
add_test(NAME IxionConcurrencyTests COMMAND IxionConcurrencyTests)

add_executable(IxionSceneTests
    Unit/SceneTests.cpp
)
target_link_libraries(IxionSceneTests PRIVATE Ixion::Engine IxionBuildOptions)
add_test(NAME IxionSceneTests COMMAND IxionSceneTests)

add_executable(IxionAssetLoaderTests
    Unit/AssetLoaderTests.cpp
)
target_link_libraries(IxionAssetLoaderTests PRIVATE Ixion::Engine IxionBuildOptions)
add_test(NAME IxionAssetLoaderTests COMMAND IxionAssetLoaderTests)

add_executable(IxionCameraTests
    Unit/CameraTests.cpp
)
target_link_libraries(IxionCameraTests PRIVATE Ixion::Engine IxionBuildOptions)
add_test(NAME IxionCameraTests COMMAND IxionCameraTests)

add_executable(IxionMaterialTests
    Unit/MaterialTests.cpp
)
target_link_libraries(IxionMaterialTests PRIVATE Ixion::Engine IxionBuildOptions)
add_test(NAME IxionMaterialTests COMMAND IxionMaterialTests)

add_executable(IxionPlatformSandbox
    Manual/PlatformSandbox.cpp
)
target_link_libraries(IxionPlatformSandbox PRIVATE Ixion::Platform IxionBuildOptions)

add_executable(IxionModuleHostTests
    Unit/ModuleHostTests.cpp
)
target_link_libraries(IxionModuleHostTests PRIVATE
    Ixion::ModuleHost
    Ixion::SampleModule
    IxionBuildOptions
)
add_test(NAME IxionModuleHostTests COMMAND IxionModuleHostTests)

add_executable(IxionRhiNullTests
    Unit/RhiNullTests.cpp
)
target_link_libraries(IxionRhiNullTests PRIVATE
    Ixion::RHI
    IxionBuildOptions
)
add_test(NAME IxionRhiNullTests COMMAND IxionRhiNullTests)

add_executable(IxionRenderGraphTests
    Unit/RenderGraphTests.cpp
)
target_link_libraries(IxionRenderGraphTests PRIVATE
    Ixion::Render
    IxionBuildOptions
)
add_test(NAME IxionRenderGraphTests COMMAND IxionRenderGraphTests)

add_executable(IxionLightTests
    Unit/LightTests.cpp
)
target_link_libraries(IxionLightTests PRIVATE
    Ixion::Render
    IxionBuildOptions
)
add_test(NAME IxionLightTests COMMAND IxionLightTests)

add_executable(IxionBindlessMaterialTests
    Unit/BindlessMaterialTests.cpp
)
target_link_libraries(IxionBindlessMaterialTests PRIVATE
    Ixion::Render
    IxionBuildOptions
)
add_test(NAME IxionBindlessMaterialTests COMMAND IxionBindlessMaterialTests)

add_executable(IxionShadowPostTests
    Unit/ShadowPostTests.cpp
)
target_link_libraries(IxionShadowPostTests PRIVATE
    Ixion::Render
    IxionBuildOptions
)
add_test(NAME IxionShadowPostTests COMMAND IxionShadowPostTests)

add_executable(IxionForwardPlusRendererTests
    Unit/ForwardPlusRendererTests.cpp
)
target_link_libraries(IxionForwardPlusRendererTests PRIVATE
    Ixion::Render
    IxionBuildOptions
)
add_test(NAME IxionForwardPlusRendererTests COMMAND IxionForwardPlusRendererTests)

add_executable(IxionRhiVulkanSandbox
    Manual/RhiVulkanSandbox.cpp
)
target_link_libraries(IxionRhiVulkanSandbox PRIVATE
    Ixion::RHI
    IxionBuildOptions
)

if (IXION_ENABLE_VULKAN AND NOT IXION_HEADLESS_ONLY)
    find_program(IXION_GLSLC_EXECUTABLE glslc HINTS "$ENV{VULKAN_SDK}/Bin")
    if (NOT IXION_GLSLC_EXECUTABLE)
        message(FATAL_ERROR "glslc not found. Ensure LunarG Vulkan SDK is installed and VULKAN_SDK is set.")
    endif()

    set(IXION_TEST_SHADER_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/Shaders")
    file(MAKE_DIRECTORY "${IXION_TEST_SHADER_OUT_DIR}")

    set(IXION_TEST_VERT_SPV "${IXION_TEST_SHADER_OUT_DIR}/rhi_test.vert.spv")
    set(IXION_TEST_FRAG_SPV "${IXION_TEST_SHADER_OUT_DIR}/rhi_test.frag.spv")
    set(IXION_DESC_VERT_SPV "${IXION_TEST_SHADER_OUT_DIR}/rhi_desc_test.vert.spv")
    set(IXION_DESC_FRAG_SPV "${IXION_TEST_SHADER_OUT_DIR}/rhi_desc_test.frag.spv")
    set(IXION_PBR_VERT_SPV  "${IXION_TEST_SHADER_OUT_DIR}/pbr_mesh.vert.spv")
    set(IXION_PBR_FRAG_SPV  "${IXION_TEST_SHADER_OUT_DIR}/pbr_mesh.frag.spv")
    set(IXION_COMP_TEST_SPV "${IXION_TEST_SHADER_OUT_DIR}/rhi_compute_test.comp.spv")
    set(IXION_BINDLESS_VERT_SPV "${IXION_TEST_SHADER_OUT_DIR}/rhi_bindless_test.vert.spv")
    set(IXION_BINDLESS_FRAG_SPV "${IXION_TEST_SHADER_OUT_DIR}/rhi_bindless_test.frag.spv")

    add_custom_command(
        OUTPUT "${IXION_TEST_VERT_SPV}"
        COMMAND "${IXION_GLSLC_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/rhi_test.vert" -o "${IXION_TEST_VERT_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/rhi_test.vert"
        COMMENT "Compiling rhi_test.vert to SPIR-V"
    )

    add_custom_command(
        OUTPUT "${IXION_TEST_FRAG_SPV}"
        COMMAND "${IXION_GLSLC_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/rhi_test.frag" -o "${IXION_TEST_FRAG_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/rhi_test.frag"
        COMMENT "Compiling rhi_test.frag to SPIR-V"
    )

    add_custom_command(
        OUTPUT "${IXION_DESC_VERT_SPV}"
        COMMAND "${IXION_GLSLC_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/rhi_desc_test.vert" -o "${IXION_DESC_VERT_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/rhi_desc_test.vert"
        COMMENT "Compiling rhi_desc_test.vert to SPIR-V"
    )

    add_custom_command(
        OUTPUT "${IXION_DESC_FRAG_SPV}"
        COMMAND "${IXION_GLSLC_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/rhi_desc_test.frag" -o "${IXION_DESC_FRAG_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/rhi_desc_test.frag"
        COMMENT "Compiling rhi_desc_test.frag to SPIR-V"
    )

    add_custom_command(
        OUTPUT "${IXION_PBR_VERT_SPV}"
        COMMAND "${IXION_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/pbr_mesh.vert" -o "${IXION_PBR_VERT_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/pbr_mesh.vert"
        COMMENT "Compiling pbr_mesh.vert to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_PBR_FRAG_SPV}"
        COMMAND "${IXION_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/pbr_mesh.frag" -o "${IXION_PBR_FRAG_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/pbr_mesh.frag"
        COMMENT "Compiling pbr_mesh.frag to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_COMP_TEST_SPV}"
        COMMAND "${IXION_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/rhi_compute_test.comp" -o "${IXION_COMP_TEST_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/rhi_compute_test.comp"
        COMMENT "Compiling rhi_compute_test.comp to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_BINDLESS_VERT_SPV}"
        COMMAND "${IXION_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/rhi_bindless_test.vert" -o "${IXION_BINDLESS_VERT_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/rhi_bindless_test.vert"
        COMMENT "Compiling rhi_bindless_test.vert to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_BINDLESS_FRAG_SPV}"
        COMMAND "${IXION_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/rhi_bindless_test.frag" -o "${IXION_BINDLESS_FRAG_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/rhi_bindless_test.frag"
        COMMENT "Compiling rhi_bindless_test.frag to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_target(IxionTestShaders
        DEPENDS
            "${IXION_TEST_VERT_SPV}"
            "${IXION_TEST_FRAG_SPV}"
            "${IXION_DESC_VERT_SPV}"
            "${IXION_DESC_FRAG_SPV}"
            "${IXION_PBR_VERT_SPV}"
            "${IXION_PBR_FRAG_SPV}"
            "${IXION_COMP_TEST_SPV}"
            "${IXION_BINDLESS_VERT_SPV}"
            "${IXION_BINDLESS_FRAG_SPV}"
    )

    add_executable(IxionRhiVulkanTests
        Unit/RhiVulkanTests.cpp
    )
    add_dependencies(IxionRhiVulkanTests IxionTestShaders)
    target_link_libraries(IxionRhiVulkanTests PRIVATE
        Ixion::Engine
        Ixion::Render
        Ixion::RHI
        IxionBuildOptions
    )
    target_compile_definitions(IxionRhiVulkanTests PRIVATE
        IXION_TEST_SHADER_DIR="${IXION_TEST_SHADER_OUT_DIR}"
    )
    add_test(NAME IxionRhiVulkanTests COMMAND IxionRhiVulkanTests)

    add_executable(IxionClusteredLightTests
        Unit/ClusteredLightTests.cpp
    )
    add_dependencies(IxionClusteredLightTests IxionRenderShaders)
    target_link_libraries(IxionClusteredLightTests PRIVATE
        Ixion::Render
        IxionBuildOptions
    )
    target_compile_definitions(IxionClusteredLightTests PRIVATE
        IXION_RENDER_SHADER_DIR="${IXION_RENDER_SHADER_OUT_DIR}"
    )
    add_test(NAME IxionClusteredLightTests COMMAND IxionClusteredLightTests)

    add_executable(IxionIblTests
        Unit/IblTests.cpp
    )
    add_dependencies(IxionIblTests IxionRenderShaders)
    target_link_libraries(IxionIblTests PRIVATE
        Ixion::Render
        IxionBuildOptions
    )
    target_compile_definitions(IxionIblTests PRIVATE
        IXION_RENDER_SHADER_DIR="${IXION_RENDER_SHADER_OUT_DIR}"
    )
    add_test(NAME IxionIblTests COMMAND IxionIblTests)

    add_executable(IxionShadowPostVulkanTests
        Unit/ShadowPostVulkanTests.cpp
    )
    add_dependencies(IxionShadowPostVulkanTests IxionRenderShaders)
    target_link_libraries(IxionShadowPostVulkanTests PRIVATE
        Ixion::Render
        IxionBuildOptions
    )
    target_compile_definitions(IxionShadowPostVulkanTests PRIVATE
        IXION_RENDER_SHADER_DIR="${IXION_RENDER_SHADER_OUT_DIR}"
    )
    add_test(NAME IxionShadowPostVulkanTests COMMAND IxionShadowPostVulkanTests)

    add_executable(IxionForwardPlusSandbox
        Manual/ForwardPlusSandbox.cpp
    )
    add_dependencies(IxionForwardPlusSandbox IxionRenderShaders)
    target_link_libraries(IxionForwardPlusSandbox PRIVATE
        Ixion::Render
        Ixion::Platform
        IxionBuildOptions
    )
    target_compile_definitions(IxionForwardPlusSandbox PRIVATE
        IXION_RENDER_SHADER_DIR="${IXION_RENDER_SHADER_OUT_DIR}"
    )
endif()

if (IXION_ENABLE_SHADER_COMPILER AND NOT IXION_HEADLESS_ONLY)
    add_executable(IxionShaderCompilerTests
        Unit/ShaderCompilerTests.cpp
    )
    target_link_libraries(IxionShaderCompilerTests PRIVATE
        Ixion::ShaderCompiler
        IxionBuildOptions
    )
    add_test(NAME IxionShaderCompilerTests COMMAND IxionShaderCompilerTests)
endif()

if (IXION_ENABLE_VULKAN AND IXION_ENABLE_SHADER_COMPILER AND NOT IXION_HEADLESS_ONLY)
    add_executable(IxionRhiTriangleSandbox
        Manual/RhiTriangleSandbox.cpp
    )
    target_link_libraries(IxionRhiTriangleSandbox PRIVATE
        Ixion::RHI
        Ixion::ShaderCompiler
        IxionBuildOptions
    )
    target_compile_definitions(IxionRhiTriangleSandbox PRIVATE
        IXION_SHADER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Shaders"
    )

    add_executable(IxionRhiMesh3DSandbox
        Manual/RhiMesh3DSandbox.cpp
    )
    target_link_libraries(IxionRhiMesh3DSandbox PRIVATE
        Ixion::Engine
        Ixion::RHI
        Ixion::ShaderCompiler
        IxionBuildOptions
    )
    target_compile_definitions(IxionRhiMesh3DSandbox PRIVATE
        IXION_SHADER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Shaders"
    )
endif()