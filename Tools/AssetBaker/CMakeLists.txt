add_library(IxionAssetBakerLib STATIC
    src/TextureBaker.cpp
    src/AssetBaker.cpp
)

add_library(Ixion::AssetBakerLib ALIAS IxionAssetBakerLib)

target_include_directories(IxionAssetBakerLib
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_include_directories(IxionAssetBakerLib SYSTEM PRIVATE
    "${CMAKE_SOURCE_DIR}/third_party/astcenc/Source"
)

target_link_libraries(IxionAssetBakerLib
    PUBLIC
        Ixion::Engine
    PRIVATE
        Ixion::Bc7Enc
        ${IXION_ASTCENC_TARGET}
        IxionBuildOptions
)

add_executable(IxionAssetBaker
    src/main.cpp
)

target_link_libraries(IxionAssetBaker
    PRIVATE
        Ixion::AssetBakerLib
        IxionBuildOptions
)
