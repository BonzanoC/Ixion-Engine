add_library(IxionCore STATIC
    src/Log.cpp
    src/Math.cpp
    src/Capabilities.cpp
    src/MemoryBudget.cpp
    src/LinearAllocator.cpp
    src/StackAllocator.cpp
    src/PoolAllocator.cpp
    src/MappedFile.cpp
)

add_library(Ixion::Core ALIAS IxionCore)

target_include_directories(IxionCore PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(IxionCore
    PUBLIC  Ixion::GLM
    PRIVATE IxionBuildOptions
)