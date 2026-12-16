#include "ixion/core/Log.h"
#include "ixion/core/MathUtils.h"
#include "ixion/engine/AssetLoader.h"
#include "ixion/engine/MeshComponent.h"
#include "ixion/engine/MeshData.h"
#include "ixion/engine/Scene.h"

#include <glm/geometric.hpp>

#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

using namespace ixion;

namespace {

int g_failedChecks = 0;

void Check(bool condition, const char* name, int line) noexcept {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] %s (line %d)\n", name, line);
        ++g_failedChecks;
    }
}

#define IX_TEST_CHECK(cond) Check((cond), #cond, __LINE__)

// Valid 2x2 RGBA8 PNG (no vertical flip):
// (0,0)=Red(255,0,0,255), (1,0)=Green(0,255,0,255),
// (0,1)=Blue(0,0,255,255), (1,1)=White(255,255,255,255)
constexpr std::array<u8, 75> kTestPng2x2{{
    0x89U, 0x50U, 0x4EU, 0x47U, 0x0DU, 0x0AU, 0x1AU, 0x0AU, 0x00U, 0x00U, 0x00U, 0x0DU, 0x49U, 0x48U, 0x44U,
    0x52U, 0x00U, 0x00U, 0x00U, 0x02U, 0x00U, 0x00U, 0x00U, 0x02U, 0x08U, 0x06U, 0x00U, 0x00U, 0x00U, 0x72U,
    0xB6U, 0x0DU, 0x24U, 0x00U, 0x00U, 0x00U, 0x12U, 0x49U, 0x44U, 0x41U, 0x54U, 0x78U, 0x9CU, 0x63U, 0xF8U,
    0xCFU, 0xC0U, 0xF0U, 0x1FU, 0x0CU, 0x81U, 0x34U, 0x18U, 0x00U, 0x00U, 0x49U, 0xC8U, 0x09U, 0xF7U, 0xF9U,
    0xABU, 0xB6U, 0x0DU, 0x00U, 0x00U, 0x00U, 0x00U, 0x49U, 0x45U, 0x4EU, 0x44U, 0xAEU, 0x42U, 0x60U, 0x82U
}};

// Minimal glTF 2.0 JSON with 1 CCW triangle facing +Z (POSITION, NORMAL, TEXCOORD_0, U16 indices, material baseColorTexture)
constexpr const char* kTestGltfWithNormals = R"json({
  "asset": { "version": "2.0" },
  "buffers": [
    {
      "byteLength": 104,
      "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAgD8AAIA/AACAPwAAAAAAAAAAAAABAAIAAAA="
    }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0,  "byteLength": 36, "target": 34962 },
    { "buffer": 0, "byteOffset": 36, "byteLength": 36, "target": 34962 },
    { "buffer": 0, "byteOffset": 72, "byteLength": 24, "target": 34962 },
    { "buffer": 0, "byteOffset": 96, "byteLength": 6,  "target": 34963 }
  ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0] },
    { "bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3" },
    { "bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC2" },
    { "bufferView": 3, "componentType": 5123, "count": 3, "type": "SCALAR" }
  ],
  "images": [
    { "uri": "textures/albedo.png" }
  ],
  "textures": [
    { "source": 0 }
  ],
  "materials": [
    {
      "name": "TestMat",
      "pbrMetallicRoughness": {
        "baseColorTexture": { "index": 0 }
      }
    }
  ],
  "meshes": [
    {
      "name": "TestTriangle",
      "primitives": [
        {
          "attributes": { "POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2 },
          "indices": 3,
          "material": 0
        }
      ]
    }
  ]
})json";

// Minimal glTF 2.0 JSON WITHOUT NORMAL attribute (tests automatic CCW normal generation)
constexpr const char* kTestGltfWithoutNormals = R"json({
  "asset": { "version": "2.0" },
  "buffers": [
    {
      "byteLength": 104,
      "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAgD8AAIA/AACAPwAAAAAAAAAAAAABAAIAAAA="
    }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0,  "byteLength": 36, "target": 34962 },
    { "buffer": 0, "byteOffset": 96, "byteLength": 6,  "target": 34963 }
  ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0] },
    { "bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR" }
  ],
  "meshes": [
    {
      "name": "NoNormalTri",
      "primitives": [
        {
          "attributes": { "POSITION": 0 },
          "indices": 1
        }
      ]
    }
  ]
})json";

// Minimal glTF 2.0 JSON with full PBR material parameters & all texture slots
constexpr const char* kTestGltfWithFullMaterial = R"json({
  "asset": { "version": "2.0" },
  "buffers": [
    {
      "byteLength": 104,
      "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAgD8AAIA/AACAPwAAAAAAAAAAAAABAAIAAAA="
    }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0,  "byteLength": 36, "target": 34962 },
    { "buffer": 0, "byteOffset": 36, "byteLength": 36, "target": 34962 },
    { "buffer": 0, "byteOffset": 72, "byteLength": 24, "target": 34962 },
    { "buffer": 0, "byteOffset": 96, "byteLength": 6,  "target": 34963 }
  ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0] },
    { "bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3" },
    { "bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC2" },
    { "bufferView": 3, "componentType": 5123, "count": 3, "type": "SCALAR" }
  ],
  "images": [
    { "uri": "tex/base.png" },
    { "uri": "tex/normal.png" },
    { "uri": "tex/mr.png" },
    { "uri": "tex/emissive.png" },
    { "uri": "tex/ao.png" }
  ],
  "textures": [
    { "source": 0 },
    { "source": 1 },
    { "source": 2 },
    { "source": 3 },
    { "source": 4 }
  ],
  "materials": [
    {
      "name": "IndustrialYellow",
      "doubleSided": true,
      "alphaMode": "MASK",
      "alphaCutoff": 0.35,
      "emissiveFactor": [0.1, 0.2, 0.3],
      "pbrMetallicRoughness": {
        "baseColorFactor": [0.9, 0.7, 0.1, 0.95],
        "metallicFactor": 0.85,
        "roughnessFactor": 0.25,
        "baseColorTexture": { "index": 0 },
        "metallicRoughnessTexture": { "index": 2 }
      },
      "normalTexture": { "index": 1 },
      "emissiveTexture": { "index": 3 },
      "occlusionTexture": { "index": 4, "strength": 0.75 }
    }
  ],
  "meshes": [
    {
      "name": "PbrTri",
      "primitives": [
        {
          "attributes": { "POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2 },
          "indices": 3,
          "material": 0
        }
      ]
    }
  ]
})json";

void TestAbiLayouts() {
    static_assert(sizeof(Vertex3D) == 48 && alignof(Vertex3D) == 4);
    static_assert(sizeof(MeshComponent) == 36 && alignof(MeshComponent) == 4);
}

void TestProceduralUnitCube() {
    const MeshData cube = CreateUnitCubeMesh();
    IX_TEST_CHECK(cube.IsValid());
    IX_TEST_CHECK(cube.vertices.size() == 24);
    IX_TEST_CHECK(cube.indices.size() == 36);
    IX_TEST_CHECK(cube.localBounds.IsValid());
    IX_TEST_CHECK(math::ApproxEqual(cube.localBounds.min, Vec3{-0.5f, -0.5f, -0.5f}));
    IX_TEST_CHECK(math::ApproxEqual(cube.localBounds.max, Vec3{ 0.5f,  0.5f,  0.5f}));

    for (const auto& v : cube.vertices) {
        IX_TEST_CHECK(math::ApproxEqual(glm::length(v.normal), 1.0f));
        const Vec3 t3{v.tangent.x, v.tangent.y, v.tangent.z};
        IX_TEST_CHECK(math::ApproxEqual(glm::length(t3), 1.0f));
        IX_TEST_CHECK(math::ApproxEqual(glm::dot(t3, v.normal), 0.0f));
        IX_TEST_CHECK(math::ApproxEqual(v.tangent.w, 1.0f));
        IX_TEST_CHECK(v.uv.x >= 0.0f && v.uv.x <= 1.0f);
        IX_TEST_CHECK(v.uv.y >= 0.0f && v.uv.y <= 1.0f);
    }

    // Verify all 12 triangles have strict outward CCW winding
    for (usize i = 0; i < cube.indices.size(); i += 3) {
        const u32 i0 = cube.indices[i + 0];
        const u32 i1 = cube.indices[i + 1];
        const u32 i2 = cube.indices[i + 2];
        IX_TEST_CHECK(i0 < cube.vertices.size());
        IX_TEST_CHECK(i1 < cube.vertices.size());
        IX_TEST_CHECK(i2 < cube.vertices.size());

        const Vec3& p0 = cube.vertices[i0].position;
        const Vec3& p1 = cube.vertices[i1].position;
        const Vec3& p2 = cube.vertices[i2].position;
        const Vec3  ccwCross = glm::cross(p1 - p0, p2 - p0);
        IX_TEST_CHECK(glm::dot(ccwCross, cube.vertices[i0].normal) > 0.0f);
        IX_TEST_CHECK(glm::dot(ccwCross, cube.vertices[i1].normal) > 0.0f);
        IX_TEST_CHECK(glm::dot(ccwCross, cube.vertices[i2].normal) > 0.0f);
    }
}

void TestImageLoading() {
    ImageData   img{};
    std::string err{};

    // 1. Decode valid 2x2 RGBA PNG from memory (no vertical flip)
    IX_TEST_CHECK(LoadImageFromMemory(kTestPng2x2, img, &err));
    IX_TEST_CHECK(err.empty());
    IX_TEST_CHECK(img.IsValid());
    IX_TEST_CHECK(img.width == 2 && img.height == 2 && img.channels == 4);
    IX_TEST_CHECK(img.pixels.size() == 16);

    // Row 0: Red (0,0), Green (1,0)
    IX_TEST_CHECK(img.pixels[0] == 255 && img.pixels[1] == 0   && img.pixels[2] == 0   && img.pixels[3] == 255);
    IX_TEST_CHECK(img.pixels[4] == 0   && img.pixels[5] == 255 && img.pixels[6] == 0   && img.pixels[7] == 255);
    // Row 1: Blue (0,1), White (1,1)
    IX_TEST_CHECK(img.pixels[8]  == 0   && img.pixels[9]  == 0   && img.pixels[10] == 255 && img.pixels[11] == 255);
    IX_TEST_CHECK(img.pixels[12] == 255 && img.pixels[13] == 255 && img.pixels[14] == 255 && img.pixels[15] == 255);

    // 2. Load same PNG from temporary file on disk
    const std::filesystem::path tempPng = std::filesystem::temp_directory_path() / "ixion_test_2x2.png";
    {
        std::ofstream out(tempPng, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(kTestPng2x2.data()), static_cast<std::streamsize>(kTestPng2x2.size()));
    }
    ImageData fileImg{};
    IX_TEST_CHECK(LoadImageFromFile(tempPng, fileImg, &err));
    IX_TEST_CHECK(fileImg.IsValid());
    IX_TEST_CHECK(fileImg.pixels == img.pixels);
    std::error_code ec{};
    std::filesystem::remove(tempPng, ec);

    // 3. Reject empty buffer, corrupt bytes, and non-existent file
    IX_TEST_CHECK(!LoadImageFromMemory({}, img, &err));
    IX_TEST_CHECK(!err.empty());
    IX_TEST_CHECK(!img.IsValid());

    const std::array<u8, 8> corruptBytes{0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02, 0x03, 0x04};
    IX_TEST_CHECK(!LoadImageFromMemory(corruptBytes, img, &err));
    IX_TEST_CHECK(!err.empty());

    IX_TEST_CHECK(!LoadImageFromFile("non_existent_ixion_image_999.png", img, &err));
    IX_TEST_CHECK(!err.empty());
}

void TestGltfLoading() {
    const auto toSpan = [](const char* text) -> std::span<const u8> {
        return std::span<const u8>(reinterpret_cast<const u8*>(text), std::strlen(text));
    };

    // 1. Load glTF with POSITION, NORMAL, TEXCOORD_0, indices & relative baseColorTexturePath
    MeshData    mesh{};
    std::string err{};
    IX_TEST_CHECK(LoadGltfMeshFromMemory(toSpan(kTestGltfWithNormals), "assets/models", mesh, &err));
    IX_TEST_CHECK(err.empty());
    IX_TEST_CHECK(mesh.IsValid());
    IX_TEST_CHECK(mesh.name == "TestTriangle");
    IX_TEST_CHECK(mesh.vertices.size() == 3);
    IX_TEST_CHECK(mesh.indices.size() == 3);
    IX_TEST_CHECK(mesh.indices[0] == 0 && mesh.indices[1] == 1 && mesh.indices[2] == 2);
    IX_TEST_CHECK(math::ApproxEqual(mesh.vertices[0].position, Vec3{0.0f, 0.0f, 0.0f}));
    IX_TEST_CHECK(math::ApproxEqual(mesh.vertices[1].position, Vec3{1.0f, 0.0f, 0.0f}));
    IX_TEST_CHECK(math::ApproxEqual(mesh.vertices[2].position, Vec3{0.0f, 1.0f, 0.0f}));
    IX_TEST_CHECK(math::ApproxEqual(mesh.vertices[0].normal, Vec3{0.0f, 0.0f, 1.0f}));
    IX_TEST_CHECK(math::ApproxEqual(mesh.vertices[2].uv.x, 0.0f) && math::ApproxEqual(mesh.vertices[2].uv.y, 0.0f));
    IX_TEST_CHECK(math::ApproxEqual(mesh.vertices[1].uv.x, 1.0f) && math::ApproxEqual(mesh.vertices[1].uv.y, 1.0f));
    IX_TEST_CHECK(math::ApproxEqual(mesh.localBounds.min, Vec3{0.0f, 0.0f, 0.0f}));
    IX_TEST_CHECK(math::ApproxEqual(mesh.localBounds.max, Vec3{1.0f, 1.0f, 0.0f}));
    IX_TEST_CHECK(mesh.baseColorTexturePath == "assets/models/textures/albedo.png");

    // Verify CCW winding
    const Vec3 ccwCross = glm::cross(mesh.vertices[1].position - mesh.vertices[0].position,
                                     mesh.vertices[2].position - mesh.vertices[0].position);
    IX_TEST_CHECK(glm::dot(ccwCross, mesh.vertices[0].normal) > 0.0f);

    // 2. Load glTF WITHOUT NORMAL -> automatic CCW flat normal generation
    MeshData autoNormalMesh{};
    IX_TEST_CHECK(LoadGltfMeshFromMemory(toSpan(kTestGltfWithoutNormals), {}, autoNormalMesh, &err));
    IX_TEST_CHECK(autoNormalMesh.IsValid());
    IX_TEST_CHECK(autoNormalMesh.vertices.size() == 3);
    for (const auto& v : autoNormalMesh.vertices) {
        IX_TEST_CHECK(math::ApproxEqual(v.normal, Vec3{0.0f, 0.0f, 1.0f}));
        IX_TEST_CHECK(math::ApproxEqual(v.tangent, Vec4{1.0f, 0.0f, 0.0f, 1.0f}));
    }

    // 3. Load glTF from temporary file on disk
    const std::filesystem::path tempGltf = std::filesystem::temp_directory_path() / "ixion_test_tri.gltf";
    {
        std::ofstream out(tempGltf, std::ios::binary | std::ios::trunc);
        out.write(kTestGltfWithNormals, static_cast<std::streamsize>(std::strlen(kTestGltfWithNormals)));
    }
    MeshData fileMesh{};
    IX_TEST_CHECK(LoadGltfMeshFromFile(tempGltf, fileMesh, &err));
    IX_TEST_CHECK(fileMesh.IsValid());
    IX_TEST_CHECK(fileMesh.vertices.size() == 3 && fileMesh.indices.size() == 3);
    std::error_code ec{};
    std::filesystem::remove(tempGltf, ec);

    // 4. Reject empty buffer, malformed JSON, and non-existent file
    IX_TEST_CHECK(!LoadGltfMeshFromMemory({}, {}, mesh, &err));
    IX_TEST_CHECK(!err.empty());

    IX_TEST_CHECK(!LoadGltfMeshFromMemory(toSpan("{ malformed json "), {}, mesh, &err));
    IX_TEST_CHECK(!err.empty());
    IX_TEST_CHECK(!mesh.IsValid());

    IX_TEST_CHECK(!LoadGltfMeshFromFile("non_existent_ixion_mesh_999.gltf", mesh, &err));
    IX_TEST_CHECK(!err.empty());

    // 5. Full PBR MaterialData extraction from glTF 2.0
    MeshData     pbrMesh{};
    MaterialData pbrMat{};
    IX_TEST_CHECK(LoadGltfMeshFromMemory(toSpan(kTestGltfWithFullMaterial), "assets/excavator", pbrMesh, &err, &pbrMat));
    IX_TEST_CHECK(err.empty());
    IX_TEST_CHECK(pbrMesh.IsValid());
    IX_TEST_CHECK(pbrMat.name == "IndustrialYellow");
    IX_TEST_CHECK(pbrMat.doubleSided);
    IX_TEST_CHECK(pbrMat.alphaMode == MaterialAlphaMode::Mask);
    IX_TEST_CHECK(math::ApproxEqual(pbrMat.alphaCutoff, 0.35f, 1e-4f));
    IX_TEST_CHECK(math::ApproxEqual(pbrMat.baseColorFactor, Vec4{0.9f, 0.7f, 0.1f, 0.95f}, 1e-4f));
    IX_TEST_CHECK(math::ApproxEqual(pbrMat.metallicFactor, 0.85f, 1e-4f));
    IX_TEST_CHECK(math::ApproxEqual(pbrMat.roughnessFactor, 0.25f, 1e-4f));
    IX_TEST_CHECK(math::ApproxEqual(pbrMat.emissiveFactor, Vec3{0.1f, 0.2f, 0.3f}, 1e-4f));
    IX_TEST_CHECK(pbrMat.baseColorTexturePath == "assets/excavator/tex/base.png");
    IX_TEST_CHECK(pbrMat.normalTexturePath == "assets/excavator/tex/normal.png");
    IX_TEST_CHECK(pbrMat.metallicRoughnessTexturePath == "assets/excavator/tex/mr.png");
    IX_TEST_CHECK(pbrMat.emissiveTexturePath == "assets/excavator/tex/emissive.png");
    IX_TEST_CHECK(pbrMat.occlusionTexturePath == "assets/excavator/tex/ao.png");
    IX_TEST_CHECK(math::ApproxEqual(pbrMat.occlusionStrength, 0.75f, 1e-4f));
}

void TestHdrImageAndProceduralSky() {
    // 1. Procedural sky HDR image validation
    const Vec3 sunDir = glm::normalize(Vec3{0.0f, 1.0f, 0.0f}); // Sun at zenith (+Y)
    const HdrImageData sky = CreateProceduralSkyHdrImage(64U, 32U, sunDir);
    IX_TEST_CHECK(sky.IsValid());
    IX_TEST_CHECK(sky.width == 64U && sky.height == 32U && sky.channels == 4U);
    for (usize i = 0U; i < sky.pixels.size(); i += 4U) {
        IX_TEST_CHECK(std::isfinite(sky.pixels[i + 0U]) && sky.pixels[i + 0U] >= 0.0f);
        IX_TEST_CHECK(std::isfinite(sky.pixels[i + 1U]) && sky.pixels[i + 1U] >= 0.0f);
        IX_TEST_CHECK(std::isfinite(sky.pixels[i + 2U]) && sky.pixels[i + 2U] >= 0.0f);
        IX_TEST_CHECK(math::ApproxEqual(sky.pixels[i + 3U], 1.0f));
    }

    // Zenith row (y = 0, near sun) must have significantly higher radiance than ground row (y = height - 1)
    const f32 zenithLum = sky.pixels[0U] + sky.pixels[1U] + sky.pixels[2U];
    const usize groundIdx = (static_cast<usize>(sky.height - 1U) * sky.width) * 4ULL;
    const f32 groundLum = sky.pixels[groundIdx + 0U] + sky.pixels[groundIdx + 1U] + sky.pixels[groundIdx + 2U];
    IX_TEST_CHECK(zenithLum > groundLum * 4.0f);

    // Reject 0x0 dimensions
    IX_TEST_CHECK(!CreateProceduralSkyHdrImage(0U, 32U).IsValid());
    IX_TEST_CHECK(!CreateProceduralSkyHdrImage(32U, 0U).IsValid());

    // 2. Load minimal valid 2x2 Radiance .hdr (uncompressed RGBE) from memory and disk
    const char hdrHeader[] = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 2\n";
    std::vector<u8> hdrBytes(hdrHeader, hdrHeader + std::strlen(hdrHeader));
    // 4 RGBE pixels: (1,0,0), (0,2,0), (4,4,4), (0,0,0)
    const std::array<u8, 16> rgbePixels{{
        128U,   0U,   0U, 129U, // R = 1.0
          0U, 128U,   0U, 130U, // G = 2.0
        128U, 128U, 128U, 131U, // RGB = 4.0 (HDR > 1.0)
          0U,   0U,   0U,   0U  // Black = 0.0
    }};
    hdrBytes.insert(hdrBytes.end(), rgbePixels.begin(), rgbePixels.end());

    HdrImageData decoded{};
    std::string  err{};
    IX_TEST_CHECK(LoadHdrImageFromMemory(hdrBytes, decoded, &err));
    IX_TEST_CHECK(err.empty());
    IX_TEST_CHECK(decoded.IsValid());
    IX_TEST_CHECK(decoded.width == 2U && decoded.height == 2U && decoded.channels == 4U);
    IX_TEST_CHECK(math::ApproxEqual(decoded.pixels[0U], 1.0f, 1e-2f) && math::ApproxEqual(decoded.pixels[3U], 1.0f));
    IX_TEST_CHECK(math::ApproxEqual(decoded.pixels[5U], 2.0f, 1e-2f));
    IX_TEST_CHECK(math::ApproxEqual(decoded.pixels[8U], 4.0f, 1e-2f));
    IX_TEST_CHECK(math::ApproxEqual(decoded.pixels[12U], 0.0f, 1e-4f));

    const std::filesystem::path tempHdr = std::filesystem::temp_directory_path() / "ixion_test_2x2.hdr";
    {
        std::ofstream out(tempHdr, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(hdrBytes.data()), static_cast<std::streamsize>(hdrBytes.size()));
    }
    HdrImageData fileHdr{};
    IX_TEST_CHECK(LoadHdrImageFromFile(tempHdr, fileHdr, &err));
    IX_TEST_CHECK(fileHdr.IsValid());
    IX_TEST_CHECK(fileHdr.pixels == decoded.pixels);
    std::error_code ec{};
    std::filesystem::remove(tempHdr, ec);

    // 3. Rejections
    IX_TEST_CHECK(!LoadHdrImageFromMemory({}, decoded, &err));
    IX_TEST_CHECK(!err.empty() && !decoded.IsValid());

    const std::array<u8, 8> badHdr{0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08};
    IX_TEST_CHECK(!LoadHdrImageFromMemory(badHdr, decoded, &err));
    IX_TEST_CHECK(!err.empty() && !decoded.IsValid());

    IX_TEST_CHECK(!LoadHdrImageFromFile("non_existent_ixion_env_999.hdr", decoded, &err));
    IX_TEST_CHECK(!err.empty());
}

void TestSceneMeshComponentIntegration() {
    Scene scene{};
    const MeshData cube = CreateUnitCubeMesh();

    const Entity parent = scene.CreateEntity("Chassis");
    const Entity child  = scene.CreateEntity("Boom");
    IX_TEST_CHECK(scene.SetParent(child, parent));

    auto& registry = scene.GetRegistry();
    registry.get<TransformComponent>(parent).local.position = Vec3{10.0f, 0.0f, 0.0f};
    registry.get<TransformComponent>(child).local.position  = Vec3{0.0f, 2.0f, 0.0f};
    scene.MarkTransformDirty(parent);

    MeshComponent parentMesh{};
    parentMesh.meshAssetId     = 1;
    parentMesh.materialAssetId = 10;
    parentMesh.localBounds     = cube.localBounds;
    parentMesh.visible         = true;
    registry.emplace<MeshComponent>(parent, parentMesh);

    MeshComponent childMesh{};
    childMesh.meshAssetId     = 2;
    childMesh.materialAssetId = 20;
    childMesh.localBounds     = cube.localBounds;
    childMesh.visible         = false;
    registry.emplace<MeshComponent>(child, childMesh);

    scene.UpdateWorldTransforms();

    u32 visitedCount = 0;
    u32 visibleCount = 0;
    auto view = registry.view<TransformComponent, MeshComponent>();
    for (const Entity entity : view) {
        const auto& transform = view.get<TransformComponent>(entity);
        const auto& meshComp  = view.get<MeshComponent>(entity);
        ++visitedCount;
        if (meshComp.visible) {
            ++visibleCount;
        }
        if (entity == child) {
            const Vec3 worldPos{transform.worldMatrix[3][0], transform.worldMatrix[3][1], transform.worldMatrix[3][2]};
            IX_TEST_CHECK(math::ApproxEqual(worldPos, Vec3{10.0f, 2.0f, 0.0f}));
            IX_TEST_CHECK(meshComp.meshAssetId == 2 && meshComp.materialAssetId == 20);
        }
    }

    IX_TEST_CHECK(visitedCount == 2);
    IX_TEST_CHECK(visibleCount == 1);
}

std::string EncodeBase64ForTest(std::span<const u8> bytes) {
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((bytes.size() + 2U) / 3U) * 4U);
    usize i = 0U;
    while (i + 3U <= bytes.size()) {
        const u32 n = (static_cast<u32>(bytes[i]) << 16U) |
                      (static_cast<u32>(bytes[i + 1U]) << 8U) |
                      static_cast<u32>(bytes[i + 2U]);
        out.push_back(kTable[(n >> 18U) & 63U]);
        out.push_back(kTable[(n >> 12U) & 63U]);
        out.push_back(kTable[(n >> 6U) & 63U]);
        out.push_back(kTable[n & 63U]);
        i += 3U;
    }
    if (i < bytes.size()) {
        const u32 b0 = bytes[i];
        const u32 b1 = (i + 1U < bytes.size()) ? bytes[i + 1U] : 0U;
        const u32 n  = (b0 << 16U) | (b1 << 8U);
        out.push_back(kTable[(n >> 18U) & 63U]);
        out.push_back(kTable[(n >> 12U) & 63U]);
        out.push_back((i + 1U < bytes.size()) ? kTable[(n >> 6U) & 63U] : '=');
        out.push_back('=');
    }
    return out;
}

std::string BuildMultiPrimEmbeddedGltfJson() {
    // Buffer layout:
    //   [0..36):    3 positions (float3)  -> (0,0,0), (1,0,0), (0,1,0)
    //   [36..72):   3 normals   (float3)  -> (0,0,1) x3
    //   [72..96):   3 uvs       (float2)  -> (0,1), (1,1), (0,0)
    //   [96..102):  3 indices   (u16)     -> 0, 1, 2
    //   [102..104): 2 bytes padding (4-byte alignment)
    //   [104..179): kTestPng2x2 (75 bytes)
    //   [179..180): 1 byte padding -> total 180 bytes
    std::vector<u8> bin(180U, 0U);
    auto writeFloats = [&](usize offset, std::initializer_list<f32> vals) {
        usize p = offset;
        for (const f32 v : vals) {
            std::memcpy(bin.data() + p, &v, sizeof(f32));
            p += sizeof(f32);
        }
    };
    writeFloats(0U, {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f});
    writeFloats(36U, {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f});
    writeFloats(72U, {0.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f});
    const std::array<u16, 3> idx{0U, 1U, 2U};
    std::memcpy(bin.data() + 96U, idx.data(), sizeof(idx));
    std::memcpy(bin.data() + 104U, kTestPng2x2.data(), kTestPng2x2.size());

    const std::string b64 = EncodeBase64ForTest(bin);

    return std::string(R"json({
  "asset": { "version": "2.0" },
  "scene": 0,
  "scenes": [ { "name": "TestMultiScene", "nodes": [0] } ],
  "nodes": [
    {
      "name": "ParentNode",
      "translation": [1.0, 2.0, 3.0],
      "rotation": [0.0, 0.0, 0.0, 1.0],
      "scale": [2.0, 2.0, 2.0],
      "children": [1]
    },
    {
      "name": "ChildMatrixNode",
      "matrix": [
        0.5, 0.0, 0.0, 0.0,
        0.0, 0.5, 0.0, 0.0,
        0.0, 0.0, 0.5, 0.0,
        0.0, 1.0, 0.0, 1.0
      ],
      "mesh": 0
    }
  ],
  "buffers": [
    {
      "byteLength": 180,
      "uri": "data:application/octet-stream;base64,)json") + b64 + R"json("
    }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0,   "byteLength": 36, "target": 34962 },
    { "buffer": 0, "byteOffset": 36,  "byteLength": 36, "target": 34962 },
    { "buffer": 0, "byteOffset": 72,  "byteLength": 24, "target": 34962 },
    { "buffer": 0, "byteOffset": 96,  "byteLength": 6,  "target": 34963 },
    { "buffer": 0, "byteOffset": 104, "byteLength": 75 }
  ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0] },
    { "bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3" },
    { "bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC2" },
    { "bufferView": 3, "componentType": 5123, "count": 3, "type": "SCALAR" }
  ],
  "images": [
    { "name": "EmbeddedPng", "bufferView": 4, "mimeType": "image/png" }
  ],
  "textures": [
    { "source": 0 }
  ],
  "materials": [
    {
      "name": "EmbeddedPbrMat",
      "doubleSided": true,
      "pbrMetallicRoughness": {
        "baseColorFactor": [0.8, 0.6, 0.4, 1.0],
        "metallicFactor": 0.75,
        "roughnessFactor": 0.25,
        "baseColorTexture": { "index": 0 }
      }
    }
  ],
  "meshes": [
    {
      "name": "DualPrimMesh",
      "primitives": [
        { "attributes": { "POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2 }, "indices": 3, "material": 0 },
        { "attributes": { "POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2 }, "indices": 3 }
      ]
    }
  ]
})json";
}

void TestProceduralSphereAndPlaneMeshes() {
    // Reject degenerate parameters
    IX_TEST_CHECK(!CreateUvSphereMesh(2U, 16U, 0.5f).IsValid());
    IX_TEST_CHECK(!CreateUvSphereMesh(16U, 2U, 0.5f).IsValid());
    IX_TEST_CHECK(!CreateUvSphereMesh(16U, 16U, 0.0f).IsValid());
    IX_TEST_CHECK(!CreateUvSphereMesh(16U, 16U, -1.0f).IsValid());
    IX_TEST_CHECK(!CreatePlaneMesh(0.0f, 10.0f, 1.0f).IsValid());
    IX_TEST_CHECK(!CreatePlaneMesh(10.0f, -2.0f, 1.0f).IsValid());
    IX_TEST_CHECK(!CreatePlaneMesh(10.0f, 10.0f, 0.0f).IsValid());

    // Valid UV sphere
    const MeshData sphere = CreateUvSphereMesh(12U, 16U, 0.5f);
    IX_TEST_CHECK(sphere.IsValid());
    IX_TEST_CHECK((sphere.indices.size() % 3U) == 0U);
    IX_TEST_CHECK(sphere.localBounds.IsValid());
    IX_TEST_CHECK(math::ApproxEqual(sphere.localBounds.min, Vec3{-0.5f, -0.5f, -0.5f}, 1e-3f));
    IX_TEST_CHECK(math::ApproxEqual(sphere.localBounds.max, Vec3{ 0.5f,  0.5f,  0.5f}, 1e-3f));

    for (const Vertex3D& v : sphere.vertices) {
        IX_TEST_CHECK(math::ApproxEqual(glm::length(v.normal), 1.0f, 1e-4f));
        const Vec3 t{v.tangent.x, v.tangent.y, v.tangent.z};
        IX_TEST_CHECK(math::ApproxEqual(glm::length(t), 1.0f, 1e-4f));
        IX_TEST_CHECK(std::fabs(glm::dot(t, v.normal)) < 1e-4f);
        IX_TEST_CHECK(math::ApproxEqual(std::fabs(v.tangent.w), 1.0f, 1e-4f));
    }

    // Verify strict outward CCW winding on every sphere triangle
    for (usize i = 0U; i + 2U < sphere.indices.size(); i += 3U) {
        const Vertex3D& v0 = sphere.vertices[sphere.indices[i + 0U]];
        const Vertex3D& v1 = sphere.vertices[sphere.indices[i + 1U]];
        const Vertex3D& v2 = sphere.vertices[sphere.indices[i + 2U]];
        const Vec3 faceN   = glm::cross(v1.position - v0.position, v2.position - v0.position);
        const Vec3 centroid = (v0.position + v1.position + v2.position) * (1.0f / 3.0f);
        IX_TEST_CHECK(glm::dot(faceN, centroid) > 0.0f);
    }

    // Valid Plane mesh
    const MeshData plane = CreatePlaneMesh(20.0f, 10.0f, 4.0f);
    IX_TEST_CHECK(plane.IsValid());
    IX_TEST_CHECK(plane.vertices.size() == 4U);
    IX_TEST_CHECK(plane.indices.size() == 6U);
    IX_TEST_CHECK(math::ApproxEqual(plane.localBounds.min, Vec3{-10.0f, 0.0f, -5.0f}));
    IX_TEST_CHECK(math::ApproxEqual(plane.localBounds.max, Vec3{ 10.0f, 0.0f,  5.0f}));
    for (usize i = 0U; i < plane.indices.size(); i += 3U) {
        const Vec3& p0 = plane.vertices[plane.indices[i + 0U]].position;
        const Vec3& p1 = plane.vertices[plane.indices[i + 1U]].position;
        const Vec3& p2 = plane.vertices[plane.indices[i + 2U]].position;
        IX_TEST_CHECK(glm::dot(glm::cross(p1 - p0, p2 - p0), Vec3{0.0f, 1.0f, 0.0f}) > 0.0f);
    }
}

void TestLoadGltfSceneAndPopulate() {
    const std::string json = BuildMultiPrimEmbeddedGltfJson();
    const std::span<const u8> bytes(reinterpret_cast<const u8*>(json.data()), json.size());

    GltfSceneData sceneData{};
    std::string   err{};
    IX_TEST_CHECK(LoadGltfSceneFromMemory(bytes, {}, sceneData, &err));
    IX_TEST_CHECK(sceneData.IsValid());
    IX_TEST_CHECK(sceneData.name == "TestMultiScene");
    IX_TEST_CHECK(sceneData.textures.size() == 1U);
    IX_TEST_CHECK(sceneData.textures[0].isEmbedded);
    IX_TEST_CHECK(sceneData.textures[0].embeddedImage.IsValid());
    IX_TEST_CHECK(sceneData.textures[0].embeddedImage.width == 2U &&
                  sceneData.textures[0].embeddedImage.height == 2U);
    // Top-left pixel (0,0) = Red (255,0,0,255)
    IX_TEST_CHECK(sceneData.textures[0].embeddedImage.pixels[0] == 255U &&
                  sceneData.textures[0].embeddedImage.pixels[1] == 0U &&
                  sceneData.textures[0].embeddedImage.pixels[2] == 0U);

    IX_TEST_CHECK(sceneData.materials.size() == 1U);
    IX_TEST_CHECK(sceneData.materials[0].baseColorTextureIndex == 0);
    IX_TEST_CHECK(sceneData.materials[0].material.doubleSided);
    IX_TEST_CHECK(math::ApproxEqual(sceneData.materials[0].material.metallicFactor, 0.75f, 1e-4f));
    IX_TEST_CHECK(math::ApproxEqual(sceneData.materials[0].material.roughnessFactor, 0.25f, 1e-4f));

    IX_TEST_CHECK(sceneData.primitives.size() == 2U);
    IX_TEST_CHECK(sceneData.primitives[0].materialIndex == 0);
    IX_TEST_CHECK(sceneData.primitives[1].materialIndex == -1);

    // Verify automatic smooth tangent generation (glTF had NO TANGENT attribute)
    for (const GltfPrimitiveAsset& prim : sceneData.primitives) {
        for (const Vertex3D& v : prim.mesh.vertices) {
            const Vec3 t{v.tangent.x, v.tangent.y, v.tangent.z};
            IX_TEST_CHECK(math::ApproxEqual(glm::length(t), 1.0f, 1e-4f));
            IX_TEST_CHECK(std::fabs(glm::dot(t, v.normal)) < 1e-4f);
            IX_TEST_CHECK(math::ApproxEqual(std::fabs(v.tangent.w), 1.0f, 1e-4f));
        }
    }

    IX_TEST_CHECK(sceneData.nodes.size() == 2U);
    IX_TEST_CHECK(sceneData.nodes[0].parentIndex == -1);
    IX_TEST_CHECK(sceneData.nodes[1].parentIndex == 0);
    IX_TEST_CHECK(sceneData.nodes[1].primitiveIndices.size() == 2U);
    IX_TEST_CHECK(sceneData.sceneBounds.IsValid());
    // Parent translate (1,2,3) scale (2,2,2) * Child translate (0,1,0) scale (0.5,0.5,0.5) =>
    // world pos = (1, 4, 3), world scale = (1, 1, 1) -> triangle [0..1, 0..1, 0] maps to [1..2, 4..5, 3]
    IX_TEST_CHECK(math::ApproxEqual(sceneData.sceneBounds.min, Vec3{1.0f, 4.0f, 3.0f}, 1e-3f));
    IX_TEST_CHECK(math::ApproxEqual(sceneData.sceneBounds.max, Vec3{2.0f, 5.0f, 3.0f}, 1e-3f));

    // Also test LoadGltfSceneFromFile via temporary .gltf on disk
    const std::filesystem::path tmpGltf = std::filesystem::temp_directory_path() / "ixion_test_multiscene.gltf";
    {
        std::ofstream ofs(tmpGltf, std::ios::binary);
        IX_TEST_CHECK(ofs.is_open());
        ofs.write(json.data(), static_cast<std::streamsize>(json.size()));
    }
    GltfSceneData fileScene{};
    IX_TEST_CHECK(LoadGltfSceneFromFile(tmpGltf, fileScene, &err));
    IX_TEST_CHECK(fileScene.primitives.size() == 2U && fileScene.nodes.size() == 2U);
    std::error_code ec{};
    std::filesystem::remove(tmpGltf, ec);

    // Populate ECS Scene and verify hierarchy, world transforms, and MeshComponents
    Scene               ecsScene{};
    std::vector<Entity> created{};
    IX_TEST_CHECK(PopulateSceneFromGltf(sceneData, ecsScene, &created));
    // 2 nodes + 1 sub-entity for second primitive on ChildMatrixNode = 3 entities
    IX_TEST_CHECK(created.size() == 3U);
    IX_TEST_CHECK(ecsScene.GetEntityCount() == 3U);

    auto& reg = ecsScene.GetRegistry();
    const auto& childRel = reg.get<RelationshipComponent>(created[1]);
    IX_TEST_CHECK(childRel.parent == created[0]);
    const auto& subRel = reg.get<RelationshipComponent>(created[2]);
    IX_TEST_CHECK(subRel.parent == created[1]);

    u32 meshEntityCount = 0U;
    auto meshView = reg.view<TransformComponent, MeshComponent>();
    for (const Entity e : meshView) {
        const auto& tf = meshView.get<TransformComponent>(e);
        const auto& mc = meshView.get<MeshComponent>(e);
        const Vec3 worldPos{tf.worldMatrix[3][0], tf.worldMatrix[3][1], tf.worldMatrix[3][2]};
        IX_TEST_CHECK(math::ApproxEqual(worldPos, Vec3{1.0f, 4.0f, 3.0f}, 1e-3f));
        IX_TEST_CHECK(mc.visible);
        if (e == created[1]) {
            IX_TEST_CHECK(mc.meshAssetId == 1U && mc.materialAssetId == 1U);
        } else if (e == created[2]) {
            IX_TEST_CHECK(mc.meshAssetId == 2U && mc.materialAssetId == 0U);
        }
        ++meshEntityCount;
    }
    IX_TEST_CHECK(meshEntityCount == 2U);

    // Rejection checks
    GltfSceneData badScene{};
    const std::string badJson = "{ invalid json";
    IX_TEST_CHECK(!LoadGltfSceneFromMemory(
        std::span<const u8>(reinterpret_cast<const u8*>(badJson.data()), badJson.size()), {}, badScene, &err));
    IX_TEST_CHECK(!LoadGltfSceneFromFile("C:/Ixion_Engine/nonexistent_scene_file.gltf", badScene, &err));
    IX_TEST_CHECK(!PopulateSceneFromGltf(badScene, ecsScene, nullptr));
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion Engine AssetLoader, Procedural Meshes & glTF Scene test suite...");

    TestAbiLayouts();
    TestProceduralUnitCube();
    TestProceduralSphereAndPlaneMeshes();
    TestImageLoading();
    TestHdrImageAndProceduralSky();
    TestGltfLoading();
    TestLoadGltfSceneAndPopulate();
    TestSceneMeshComponentIntegration();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL ASSET LOADER TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "ASSET LOADER TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}
