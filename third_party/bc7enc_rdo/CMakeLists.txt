add_library(IxionBc7Enc STATIC
    bc7enc.cpp
)

add_library(Ixion::Bc7Enc ALIAS IxionBc7Enc)

target_include_directories(IxionBc7Enc SYSTEM PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

if (MSVC)
    target_compile_options(IxionBc7Enc PRIVATE /w)
else()
    target_compile_options(IxionBc7Enc PRIVATE -w)
endif()
