set(IXION_PLATFORM_SOURCES
    src/PlatformDetection.cpp
    src/Input.cpp
    src/NullWindow.cpp
    src/WindowFactory.cpp
    src/Process.cpp
)

if (NOT IXION_HEADLESS_ONLY)
    set(IXION_SDL3_DIR "${CMAKE_SOURCE_DIR}/third_party/sdl3")
    if (NOT EXISTS "${IXION_SDL3_DIR}/CMakeLists.txt")
        message(FATAL_ERROR "SDL3 source not found at ${IXION_SDL3_DIR}. Extract SDL3 source release there or configure with -DIXION_HEADLESS_ONLY=ON.")
    endif()

    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(SDL_DISABLE_INSTALL ON CACHE BOOL "" FORCE)

    # Trim unused subsystems to keep embedded/desktop binaries minimal
    set(SDL_AUDIO OFF CACHE BOOL "" FORCE)
    set(SDL_RENDER OFF CACHE BOOL "" FORCE)
    set(SDL_CAMERA OFF CACHE BOOL "" FORCE)
    set(SDL_JOYSTICK OFF CACHE BOOL "" FORCE)
    set(SDL_HAPTIC OFF CACHE BOOL "" FORCE)
    set(SDL_HIDAPI OFF CACHE BOOL "" FORCE)
    set(SDL_SENSOR OFF CACHE BOOL "" FORCE)
    set(SDL_POWER OFF CACHE BOOL "" FORCE)
    set(SDL_TRAY OFF CACHE BOOL "" FORCE)
    set(SDL_DIALOG OFF CACHE BOOL "" FORCE)
    set(SDL_GPU OFF CACHE BOOL "" FORCE)

    add_subdirectory("${IXION_SDL3_DIR}" "${CMAKE_BINARY_DIR}/third_party/sdl3" EXCLUDE_FROM_ALL)
    list(APPEND IXION_PLATFORM_SOURCES src/SdlWindow.cpp)
endif()

add_library(IxionPlatform STATIC ${IXION_PLATFORM_SOURCES})
add_library(Ixion::Platform ALIAS IxionPlatform)

target_include_directories(IxionPlatform PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(IxionPlatform
    PUBLIC  Ixion::Core
    PRIVATE IxionBuildOptions
)

if (IXION_HEADLESS_ONLY)
    target_compile_definitions(IxionPlatform PUBLIC IXION_HEADLESS_ONLY=1)
else()
    target_link_libraries(IxionPlatform PRIVATE SDL3::SDL3-static)
endif()