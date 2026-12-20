add_library(IxionRender STATIC
    src/TransientResourcePool.cpp
    src/RenderGraph.cpp
    src/ClusteredLightSystem.cpp
    src/ForwardPlusPass.cpp
    src/BindlessMaterialRegistry.cpp
    src/IblBuilder.cpp
    src/ShadowMapPass.cpp
    src/PostProcessPass.cpp
    src/GpuCullingSystem.cpp
    src/HiZPyramidPass.cpp
    src/ForwardPlusRenderer.cpp
    src/IndustrialStressScene.cpp
)

add_library(Ixion::Render ALIAS IxionRender)

target_include_directories(IxionRender PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(IxionRender
    PUBLIC
        Ixion::Engine
        Ixion::RHI
    PRIVATE
        IxionBuildOptions
)

if (IXION_USE_VULKAN)
    find_program(IXION_RENDER_GLSLC_EXECUTABLE glslc HINTS "$ENV{VULKAN_SDK}/Bin")
    if (NOT IXION_RENDER_GLSLC_EXECUTABLE)
        if (NOT IXION_HEADLESS_ONLY)
            message(FATAL_ERROR "glslc not found for IxionRenderShaders. Ensure LunarG Vulkan SDK is installed and VULKAN_SDK is set.")
        else()
            message(STATUS "glslc not found in headless Vulkan build; skipping IxionRenderShaders (.spv provided at runtime via --shaders=).")
            set(IXION_RENDER_SHADER_OUT_DIR "" CACHE INTERNAL "Compiled Ixion::Render SPIR-V shader output directory")
        endif()
    endif()
endif()

if (IXION_USE_VULKAN AND IXION_RENDER_GLSLC_EXECUTABLE)

    set(IXION_RENDER_SHADER_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/Shaders"
        CACHE INTERNAL "Compiled Ixion::Render SPIR-V shader output directory")
    file(MAKE_DIRECTORY "${IXION_RENDER_SHADER_OUT_DIR}")

    set(IXION_CLUSTER_BUILD_SPV   "${IXION_RENDER_SHADER_OUT_DIR}/cluster_build.comp.spv")
    set(IXION_CLUSTER_CULL_SPV    "${IXION_RENDER_SHADER_OUT_DIR}/cluster_cull.comp.spv")
    set(IXION_DEPTH_PREPASS_SPV   "${IXION_RENDER_SHADER_OUT_DIR}/depth_prepass.vert.spv")
    set(IXION_FORWARD_VERT_SPV    "${IXION_RENDER_SHADER_OUT_DIR}/forward_plus.vert.spv")
    set(IXION_FORWARD_FRAG_SPV    "${IXION_RENDER_SHADER_OUT_DIR}/forward_plus.frag.spv")
    set(IXION_IBL_BRDF_SPV        "${IXION_RENDER_SHADER_OUT_DIR}/ibl_brdf_lut.comp.spv")
    set(IXION_IBL_EQUIRECT_SPV    "${IXION_RENDER_SHADER_OUT_DIR}/ibl_equirect_to_cube.comp.spv")
    set(IXION_IBL_IRRADIANCE_SPV  "${IXION_RENDER_SHADER_OUT_DIR}/ibl_irradiance.comp.spv")
    set(IXION_IBL_PREFILTER_SPV   "${IXION_RENDER_SHADER_OUT_DIR}/ibl_prefilter.comp.spv")
    set(IXION_BINDLESS_VERT_SPV   "${IXION_RENDER_SHADER_OUT_DIR}/forward_plus_pbr_bindless.vert.spv")
    set(IXION_BINDLESS_FRAG_SPV   "${IXION_RENDER_SHADER_OUT_DIR}/forward_plus_pbr_bindless.frag.spv")
    set(IXION_SHADOW_DEPTH_SPV    "${IXION_RENDER_SHADER_OUT_DIR}/shadow_depth.vert.spv")
    set(IXION_BLOOM_DOWN_SPV      "${IXION_RENDER_SHADER_OUT_DIR}/bloom_downsample.comp.spv")
    set(IXION_BLOOM_UP_SPV        "${IXION_RENDER_SHADER_OUT_DIR}/bloom_upsample.comp.spv")
    set(IXION_TONEMAP_VERT_SPV    "${IXION_RENDER_SHADER_OUT_DIR}/tonemap_composite.vert.spv")
    set(IXION_TONEMAP_FRAG_SPV    "${IXION_RENDER_SHADER_OUT_DIR}/tonemap_composite.frag.spv")
    set(IXION_MESHLET_TASK_SPV    "${IXION_RENDER_SHADER_OUT_DIR}/meshlet_opportunistic.task.spv")
    set(IXION_MESHLET_MESH_SPV    "${IXION_RENDER_SHADER_OUT_DIR}/meshlet_opportunistic.mesh.spv")
    set(IXION_MESHLET_DEPTH_SPV   "${IXION_RENDER_SHADER_OUT_DIR}/meshlet_depth.mesh.spv")
    set(IXION_GPU_CULL_COMP_SPV   "${IXION_RENDER_SHADER_OUT_DIR}/gpu_cull_meshlets.comp.spv")
    set(IXION_GPU_DRIVEN_VERT_SPV "${IXION_RENDER_SHADER_OUT_DIR}/forward_plus_gpu_driven.vert.spv")
    set(IXION_GPU_DRIVEN_DEPTH_SPV "${IXION_RENDER_SHADER_OUT_DIR}/depth_prepass_gpu_driven.vert.spv")
    set(IXION_HIZ_DOWNSAMPLE_SPV   "${IXION_RENDER_SHADER_OUT_DIR}/hiz_downsample.comp.spv")
    set(IXION_MESHLET_IND_TASK_SPV  "${IXION_RENDER_SHADER_OUT_DIR}/meshlet_indirect.task.spv")
    set(IXION_MESHLET_IND_MESH_SPV  "${IXION_RENDER_SHADER_OUT_DIR}/meshlet_indirect.mesh.spv")
    set(IXION_MESHLET_IND_DEPTH_SPV "${IXION_RENDER_SHADER_OUT_DIR}/meshlet_indirect_depth.mesh.spv")

    add_custom_command(
        OUTPUT "${IXION_CLUSTER_BUILD_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/cluster_build.comp" -o "${IXION_CLUSTER_BUILD_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/cluster_build.comp"
        COMMENT "Compiling cluster_build.comp to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_CLUSTER_CULL_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/cluster_cull.comp" -o "${IXION_CLUSTER_CULL_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/cluster_cull.comp"
        COMMENT "Compiling cluster_cull.comp to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_DEPTH_PREPASS_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/depth_prepass.vert" -o "${IXION_DEPTH_PREPASS_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/depth_prepass.vert"
        COMMENT "Compiling depth_prepass.vert to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_FORWARD_VERT_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/forward_plus.vert" -o "${IXION_FORWARD_VERT_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/forward_plus.vert"
        COMMENT "Compiling forward_plus.vert to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_FORWARD_FRAG_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/forward_plus.frag" -o "${IXION_FORWARD_FRAG_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/forward_plus.frag"
        COMMENT "Compiling forward_plus.frag to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_IBL_BRDF_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/ibl_brdf_lut.comp" -o "${IXION_IBL_BRDF_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/ibl_brdf_lut.comp"
        COMMENT "Compiling ibl_brdf_lut.comp to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_IBL_EQUIRECT_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/ibl_equirect_to_cube.comp" -o "${IXION_IBL_EQUIRECT_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/ibl_equirect_to_cube.comp"
        COMMENT "Compiling ibl_equirect_to_cube.comp to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_IBL_IRRADIANCE_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/ibl_irradiance.comp" -o "${IXION_IBL_IRRADIANCE_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/ibl_irradiance.comp"
        COMMENT "Compiling ibl_irradiance.comp to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_IBL_PREFILTER_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/ibl_prefilter.comp" -o "${IXION_IBL_PREFILTER_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/ibl_prefilter.comp"
        COMMENT "Compiling ibl_prefilter.comp to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_BINDLESS_VERT_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/forward_plus_pbr_bindless.vert" -o "${IXION_BINDLESS_VERT_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/forward_plus_pbr_bindless.vert"
        COMMENT "Compiling forward_plus_pbr_bindless.vert to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_BINDLESS_FRAG_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/forward_plus_pbr_bindless.frag" -o "${IXION_BINDLESS_FRAG_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/forward_plus_pbr_bindless.frag"
        COMMENT "Compiling forward_plus_pbr_bindless.frag to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_SHADOW_DEPTH_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/shadow_depth.vert" -o "${IXION_SHADOW_DEPTH_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/shadow_depth.vert"
        COMMENT "Compiling shadow_depth.vert to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_BLOOM_DOWN_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/bloom_downsample.comp" -o "${IXION_BLOOM_DOWN_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/bloom_downsample.comp"
        COMMENT "Compiling bloom_downsample.comp to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_BLOOM_UP_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/bloom_upsample.comp" -o "${IXION_BLOOM_UP_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/bloom_upsample.comp"
        COMMENT "Compiling bloom_upsample.comp to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_TONEMAP_VERT_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/tonemap_composite.vert" -o "${IXION_TONEMAP_VERT_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/tonemap_composite.vert"
        COMMENT "Compiling tonemap_composite.vert to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_TONEMAP_FRAG_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/tonemap_composite.frag" -o "${IXION_TONEMAP_FRAG_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/tonemap_composite.frag"
        COMMENT "Compiling tonemap_composite.frag to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_MESHLET_TASK_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 -fshader-stage=task "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/meshlet_opportunistic.task" -o "${IXION_MESHLET_TASK_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/meshlet_opportunistic.task"
        COMMENT "Compiling meshlet_opportunistic.task to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_MESHLET_MESH_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 -fshader-stage=mesh "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/meshlet_opportunistic.mesh" -o "${IXION_MESHLET_MESH_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/meshlet_opportunistic.mesh"
        COMMENT "Compiling meshlet_opportunistic.mesh to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_MESHLET_DEPTH_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 -fshader-stage=mesh "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/meshlet_depth.mesh" -o "${IXION_MESHLET_DEPTH_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/meshlet_depth.mesh"
        COMMENT "Compiling meshlet_depth.mesh to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_GPU_CULL_COMP_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/gpu_cull_meshlets.comp" -o "${IXION_GPU_CULL_COMP_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/gpu_cull_meshlets.comp"
        COMMENT "Compiling gpu_cull_meshlets.comp to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_GPU_DRIVEN_VERT_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/forward_plus_gpu_driven.vert" -o "${IXION_GPU_DRIVEN_VERT_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/forward_plus_gpu_driven.vert"
        COMMENT "Compiling forward_plus_gpu_driven.vert to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_GPU_DRIVEN_DEPTH_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/depth_prepass_gpu_driven.vert" -o "${IXION_GPU_DRIVEN_DEPTH_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/depth_prepass_gpu_driven.vert"
        COMMENT "Compiling depth_prepass_gpu_driven.vert to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_HIZ_DOWNSAMPLE_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/hiz_downsample.comp" -o "${IXION_HIZ_DOWNSAMPLE_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/hiz_downsample.comp"
        COMMENT "Compiling hiz_downsample.comp to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_MESHLET_IND_TASK_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 -fshader-stage=task "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/meshlet_indirect.task" -o "${IXION_MESHLET_IND_TASK_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/meshlet_indirect.task"
        COMMENT "Compiling meshlet_indirect.task to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_MESHLET_IND_MESH_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 -fshader-stage=mesh "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/meshlet_indirect.mesh" -o "${IXION_MESHLET_IND_MESH_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/meshlet_indirect.mesh"
        COMMENT "Compiling meshlet_indirect.mesh to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_command(
        OUTPUT "${IXION_MESHLET_IND_DEPTH_SPV}"
        COMMAND "${IXION_RENDER_GLSLC_EXECUTABLE}" --target-env=vulkan1.3 -fshader-stage=mesh "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/meshlet_indirect_depth.mesh" -o "${IXION_MESHLET_IND_DEPTH_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/meshlet_indirect_depth.mesh"
        COMMENT "Compiling meshlet_indirect_depth.mesh to SPIR-V 1.6 (vulkan1.3)"
    )

    add_custom_target(IxionRenderShaders
        DEPENDS
            "${IXION_CLUSTER_BUILD_SPV}"
            "${IXION_CLUSTER_CULL_SPV}"
            "${IXION_DEPTH_PREPASS_SPV}"
            "${IXION_FORWARD_VERT_SPV}"
            "${IXION_FORWARD_FRAG_SPV}"
            "${IXION_IBL_BRDF_SPV}"
            "${IXION_IBL_EQUIRECT_SPV}"
            "${IXION_IBL_IRRADIANCE_SPV}"
            "${IXION_IBL_PREFILTER_SPV}"
            "${IXION_BINDLESS_VERT_SPV}"
            "${IXION_BINDLESS_FRAG_SPV}"
            "${IXION_SHADOW_DEPTH_SPV}"
            "${IXION_BLOOM_DOWN_SPV}"
            "${IXION_BLOOM_UP_SPV}"
            "${IXION_TONEMAP_VERT_SPV}"
            "${IXION_TONEMAP_FRAG_SPV}"
            "${IXION_MESHLET_TASK_SPV}"
            "${IXION_MESHLET_MESH_SPV}"
            "${IXION_MESHLET_DEPTH_SPV}"
            "${IXION_GPU_CULL_COMP_SPV}"
            "${IXION_GPU_DRIVEN_VERT_SPV}"
            "${IXION_GPU_DRIVEN_DEPTH_SPV}"
            "${IXION_HIZ_DOWNSAMPLE_SPV}"
            "${IXION_MESHLET_IND_TASK_SPV}"
            "${IXION_MESHLET_IND_MESH_SPV}"
            "${IXION_MESHLET_IND_DEPTH_SPV}"
    )

    add_dependencies(IxionRender IxionRenderShaders)
endif()
