find_package(Vulkan REQUIRED COMPONENTS shaderc_combined)

add_library(IxionShaderCompiler STATIC
    src/ShaderCompiler.cpp
)
add_library(Ixion::ShaderCompiler ALIAS IxionShaderCompiler)

target_include_directories(IxionShaderCompiler PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_include_directories(IxionShaderCompiler SYSTEM PRIVATE
    ${Vulkan_INCLUDE_DIRS}
)

target_link_libraries(IxionShaderCompiler
    PUBLIC  Ixion::Core
    PRIVATE Vulkan::shaderc_combined IxionBuildOptions
)

add_executable(IxionShaderTool
    src/ShaderToolMain.cpp
)

target_link_libraries(IxionShaderTool PRIVATE
    Ixion::ShaderCompiler
    IxionBuildOptions
)