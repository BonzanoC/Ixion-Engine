add_executable(IxionRuntime
    src/main.cpp
)

target_link_libraries(IxionRuntime PRIVATE
    Ixion::ModuleHost
    Ixion::SampleModule
    IxionBuildOptions
)

if (IXION_ENABLE_VULKAN AND NOT IXION_HEADLESS_ONLY)
    target_link_libraries(IxionRuntime PRIVATE
        Ixion::Render
    )
    add_dependencies(IxionRuntime IxionRenderShaders)
    target_compile_definitions(IxionRuntime PRIVATE
        IXION_RUNTIME_HAS_RENDERER=1
        IXION_RENDER_SHADER_DIR="${IXION_RENDER_SHADER_OUT_DIR}"
    )
endif()
