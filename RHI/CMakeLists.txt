set(IXION_RHI_SOURCES
    src/RhiFactory.cpp
    src/Null/NullRhiDevice.cpp
)

set(IXION_RHI_USE_VULKAN OFF)
if (IXION_USE_VULKAN)
    find_package(Vulkan REQUIRED)
    list(APPEND IXION_RHI_SOURCES
        src/Vulkan/VulkanMemory.cpp
        src/Vulkan/VulkanDevice.cpp
        src/Vulkan/VulkanSwapchain.cpp
        src/Vulkan/VulkanCommandList.cpp
    )
    set(IXION_RHI_USE_VULKAN ON)
endif()

add_library(IxionRHI STATIC ${IXION_RHI_SOURCES})
add_library(Ixion::RHI ALIAS IxionRHI)

target_include_directories(IxionRHI PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(IxionRHI
    PUBLIC  Ixion::Core Ixion::Platform
    PRIVATE IxionBuildOptions
)

if (IXION_RHI_USE_VULKAN)
    target_link_libraries(IxionRHI PRIVATE Vulkan::Vulkan Ixion::VMA)
    target_compile_definitions(IxionRHI PRIVATE IXION_HAS_VULKAN=1)
    if (IXION_HEADLESS_ONLY)
        target_compile_definitions(IxionRHI PRIVATE IXION_VULKAN_HEADLESS=1)
    elseif (WIN32)
        target_compile_definitions(IxionRHI PRIVATE
            VK_USE_PLATFORM_WIN32_KHR
            WIN32_LEAN_AND_MEAN
            NOMINMAX
        )
    endif()
endif()