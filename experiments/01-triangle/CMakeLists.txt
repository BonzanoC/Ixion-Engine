cmake_minimum_required(VERSION 3.28)
project(IxionTriangle)

# 1. C++20 Estricto
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Vulkan REQUIRED)

include(FetchContent)
FetchContent_Declare(
    glfw
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG        3.4
)
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(glfw)

add_executable(Triangle main.cpp)

# 2. Warnings Estrictos
if(MSVC)
    target_compile_options(Triangle PRIVATE /W4 /permissive-)
else()
    target_compile_options(Triangle PRIVATE -Wall -Wextra -Wpedantic)
endif()

target_link_libraries(Triangle PRIVATE Vulkan::Vulkan glfw)

# 3. Copia automática de shaders al directorio del ejecutable
add_custom_command(TARGET Triangle POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders"
    "$<TARGET_FILE_DIR:Triangle>/shaders"
)