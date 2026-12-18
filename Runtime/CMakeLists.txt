add_executable(IxionRuntime
    src/main.cpp
)

target_link_libraries(IxionRuntime PRIVATE
    Ixion::ModuleHost
    Ixion::SampleModule
    IxionBuildOptions
)

if (IXION_USE_VULKAN)
    target_link_libraries(IxionRuntime PRIVATE
        Ixion::Render
    )
    target_compile_definitions(IxionRuntime PRIVATE
        IXION_RUNTIME_HAS_RENDERER=1
    )
    if (TARGET IxionRenderShaders)
        add_dependencies(IxionRuntime IxionRenderShaders)
        target_compile_definitions(IxionRuntime PRIVATE
            IXION_RENDER_SHADER_DIR="${IXION_RENDER_SHADER_OUT_DIR}"
        )
    else()
        target_compile_definitions(IxionRuntime PRIVATE
            IXION_RENDER_SHADER_DIR=""
        )
    endif()
endif()
