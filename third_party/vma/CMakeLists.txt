add_library(IxionVMA INTERFACE)
add_library(Ixion::VMA ALIAS IxionVMA)

target_include_directories(IxionVMA SYSTEM INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)