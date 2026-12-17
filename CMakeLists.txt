cmake_minimum_required(VERSION 3.20)
project(IxionEngine VERSION 0.0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(IXION_BUILD_TESTS "Build Ixion unit tests" ON)
option(IXION_HEADLESS_ONLY "Disable WSI/windowing backends for headless Level-1 targets" OFF)
option(IXION_ENABLE_VULKAN "Enable Vulkan RHI backend when not in headless-only mode" ON)
option(IXION_ENABLE_SHADER_COMPILER "Enable optional GLSL-to-SPIR-V shader compiler tool (shaderc)" ON)
option(IXION_BUILD_EDITOR "Build Ixion Editor and ImGui UI library" ON)
option(IXION_BUILD_ASSET_BAKER "Build offline AssetBaker CLI with BC7/ASTC encoders" ON)

if (IXION_BUILD_EDITOR AND NOT IXION_HEADLESS_ONLY)
    set(IXION_EDITOR_ENABLED ON)
else()
    set(IXION_EDITOR_ENABLED OFF)
endif()

if (IXION_BUILD_ASSET_BAKER AND NOT IXION_HEADLESS_ONLY)
    set(IXION_ASSET_BAKER_ENABLED ON)
else()
    set(IXION_ASSET_BAKER_ENABLED OFF)
endif()

add_library(IxionBuildOptions INTERFACE)

if (MSVC)
    target_compile_options(IxionBuildOptions INTERFACE
        /W4
        /permissive-
        $<$<CONFIG:Release>:/Gy>
    )
    target_link_options(IxionBuildOptions INTERFACE
        $<$<CONFIG:Release>:/OPT:REF>
        $<$<CONFIG:Release>:/OPT:ICF>
    )
else()
    target_compile_options(IxionBuildOptions INTERFACE
        -Wall
        -Wextra
        -Wpedantic
        $<$<CONFIG:Release>:-ffunction-sections>
        $<$<CONFIG:Release>:-fdata-sections>
    )
    target_link_options(IxionBuildOptions INTERFACE
        $<$<CONFIG:Release>:-Wl,--gc-sections>
    )
endif()

add_subdirectory(third_party/glm)
add_subdirectory(third_party/entt)
add_subdirectory(third_party/vma)
add_subdirectory(third_party/stb)
add_subdirectory(third_party/cgltf)
add_subdirectory(Core)
add_subdirectory(Platform)
add_subdirectory(RHI)
add_subdirectory(Engine)
add_subdirectory(Engine/Render)
add_subdirectory(ModuleHost)
add_subdirectory(Testing/Samples)
add_subdirectory(Runtime)

if (IXION_EDITOR_ENABLED)
    add_subdirectory(third_party/imgui)
    add_subdirectory(Editor)
endif()

if (IXION_ASSET_BAKER_ENABLED)
    add_subdirectory(third_party/bc7enc_rdo)

    set(ASTCENC_CLI OFF CACHE BOOL "" FORCE)
    set(ASTCENC_UNITTEST OFF CACHE BOOL "" FORCE)
    set(ASTCENC_SHAREDLIB OFF CACHE BOOL "" FORCE)
    set(ASTCENC_WERROR OFF CACHE BOOL "" FORCE)
    if (CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64|ARM64")
        set(ASTCENC_ISA_NEON ON CACHE BOOL "" FORCE)
        set(IXION_ASTCENC_TARGET astcenc-neon-static)
    elseif (CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")
        set(ASTCENC_ISA_AVX2 ON CACHE BOOL "" FORCE)
        set(IXION_ASTCENC_TARGET astcenc-avx2-static)
    else()
        set(ASTCENC_ISA_NONE ON CACHE BOOL "" FORCE)
        set(IXION_ASTCENC_TARGET astcenc-none-static)
    endif()

    add_subdirectory(third_party/astcenc EXCLUDE_FROM_ALL)
    if (TARGET ${IXION_ASTCENC_TARGET})
        if (MSVC)
            target_compile_options(${IXION_ASTCENC_TARGET} PRIVATE /w)
        else()
            target_compile_options(${IXION_ASTCENC_TARGET} PRIVATE -w)
        endif()
    endif()

    add_subdirectory(Tools/AssetBaker)
endif()

if (IXION_BUILD_TESTS)
    enable_testing()
    add_subdirectory(Testing)
endif()

if (IXION_ENABLE_SHADER_COMPILER AND NOT IXION_HEADLESS_ONLY)
    add_subdirectory(Tools/ShaderCompiler)
endif()