add_executable(IxionRuntime
    src/main.cpp
)

target_link_libraries(IxionRuntime PRIVATE
    Ixion::ModuleHost
    Ixion::SampleModule
    IxionBuildOptions
)