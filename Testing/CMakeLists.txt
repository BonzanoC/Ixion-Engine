find_package(Threads REQUIRED)

add_executable(IxionMemoryTests
    Unit/MemoryTests.cpp
)
target_link_libraries(IxionMemoryTests PRIVATE Ixion::Core IxionBuildOptions)
add_test(NAME IxionMemoryTests COMMAND IxionMemoryTests)

add_executable(IxionMathTests
    Unit/MathTests.cpp
)
target_link_libraries(IxionMathTests PRIVATE Ixion::Core IxionBuildOptions)
add_test(NAME IxionMathTests COMMAND IxionMathTests)

add_executable(IxionPlatformTests
    Unit/PlatformTests.cpp
)
target_link_libraries(IxionPlatformTests PRIVATE Ixion::Platform IxionBuildOptions)
add_test(NAME IxionPlatformTests COMMAND IxionPlatformTests)

add_executable(IxionCapabilitiesTests
    Unit/CapabilitiesTests.cpp
)
target_link_libraries(IxionCapabilitiesTests PRIVATE Ixion::Core IxionBuildOptions)
add_test(NAME IxionCapabilitiesTests COMMAND IxionCapabilitiesTests)

add_executable(IxionConcurrencyTests
    Unit/ConcurrencyTests.cpp
)
target_link_libraries(IxionConcurrencyTests PRIVATE Ixion::Core Threads::Threads IxionBuildOptions)
add_test(NAME IxionConcurrencyTests COMMAND IxionConcurrencyTests)

add_executable(IxionSceneTests
    Unit/SceneTests.cpp
)
target_link_libraries(IxionSceneTests PRIVATE Ixion::Engine IxionBuildOptions)
add_test(NAME IxionSceneTests COMMAND IxionSceneTests)

add_executable(IxionPlatformSandbox
    Manual/PlatformSandbox.cpp
)
target_link_libraries(IxionPlatformSandbox PRIVATE Ixion::Platform IxionBuildOptions)

add_executable(IxionModuleHostTests
    Unit/ModuleHostTests.cpp
)
target_link_libraries(IxionModuleHostTests PRIVATE
    Ixion::ModuleHost
    Ixion::SampleModule
    IxionBuildOptions
)
add_test(NAME IxionModuleHostTests COMMAND IxionModuleHostTests)