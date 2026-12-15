add_library(IxionSTB INTERFACE)
add_library(Ixion::STB ALIAS IxionSTB)

target_include_directories(IxionSTB SYSTEM INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
