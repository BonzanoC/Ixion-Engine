cmake_minimum_required(VERSION 3.28)
project(IxionTexturedCube)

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

add_executable(TexturedCube main.cpp)

if(MSVC)
    target_compile_options(TexturedCube PRIVATE /W4 /permissive-)
else()
    target_compile_options(TexturedCube PRIVATE -Wall -Wextra -Wpedantic)
endif()

target_link_libraries(TexturedCube PRIVATE Vulkan::Vulkan glfw)

# Copia de shaders y texturas
add_custom_command(TARGET TexturedCube POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders"
    "$<TARGET_FILE_DIR:TexturedCube>/shaders"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
    "${CMAKE_CURRENT_SOURCE_DIR}/textures"
    "$<TARGET_FILE_DIR:TexturedCube>/textures"
)