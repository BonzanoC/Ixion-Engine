add_library(IxionGLM INTERFACE)
add_library(Ixion::GLM ALIAS IxionGLM)

target_include_directories(IxionGLM SYSTEM INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_compile_definitions(IxionGLM INTERFACE
    GLM_FORCE_RADIANS
    GLM_FORCE_DEPTH_ZERO_TO_ONE
    GLM_FORCE_SILENT_WARNINGS
)