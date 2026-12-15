add_library(IxionEnTT INTERFACE)
add_library(Ixion::EnTT ALIAS IxionEnTT)

target_include_directories(IxionEnTT SYSTEM INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)