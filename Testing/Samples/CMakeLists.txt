add_library(IxionSampleModule STATIC
    SampleModule.cpp
)

add_library(Ixion::SampleModule ALIAS IxionSampleModule)

target_include_directories(IxionSampleModule PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(IxionSampleModule
    PUBLIC  Ixion::ModuleHost
    PRIVATE IxionBuildOptions
)