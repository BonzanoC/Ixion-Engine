add_library(IxionEngine STATIC
    src/Scene.cpp
    src/SceneSerializer.cpp
    src/ScenePicking.cpp
    src/PakArchive.cpp
    src/ThirdPartyAssets.cpp
    src/AssetLoader.cpp
    src/Camera.cpp
    src/Material.cpp
    src/Light.cpp
    src/MeshOptimizer.cpp
)

add_library(Ixion::Engine ALIAS IxionEngine)

target_include_directories(IxionEngine PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(IxionEngine
    PUBLIC  Ixion::Core Ixion::EnTT
    PRIVATE Ixion::STB Ixion::CGLTF Ixion::MeshOptimizer IxionBuildOptions
)