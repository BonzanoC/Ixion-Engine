add_library(IxionCGLTF INTERFACE)
add_library(Ixion::CGLTF ALIAS IxionCGLTF)

target_include_directories(IxionCGLTF SYSTEM INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
