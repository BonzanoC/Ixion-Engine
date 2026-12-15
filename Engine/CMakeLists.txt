add_library(IxionEngine STATIC
    src/Scene.cpp
)

add_library(Ixion::Engine ALIAS IxionEngine)

target_include_directories(IxionEngine PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(IxionEngine
    PUBLIC  Ixion::Core Ixion::EnTT
    PRIVATE IxionBuildOptions
)