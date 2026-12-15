add_library(IxionModuleHost STATIC
    src/ModuleHost.cpp
)

add_library(Ixion::ModuleHost ALIAS IxionModuleHost)

target_include_directories(IxionModuleHost PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(IxionModuleHost
    PUBLIC  Ixion::Engine Ixion::Platform Ixion::RHI
    PRIVATE IxionBuildOptions
)