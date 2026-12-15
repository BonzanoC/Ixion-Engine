cmake_minimum_required(VERSION 3.20)
project(IxionEngine VERSION 0.0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(IXION_BUILD_TESTS "Build Ixion unit tests" ON)
option(IXION_HEADLESS_ONLY "Disable WSI/windowing backends for headless Level-1 targets" OFF)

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
add_subdirectory(Core)
add_subdirectory(Platform)
add_subdirectory(Engine)
add_subdirectory(ModuleHost)
add_subdirectory(Testing/Samples)
add_subdirectory(Runtime)

if (IXION_BUILD_TESTS)
    enable_testing()
    add_subdirectory(Testing)
endif()