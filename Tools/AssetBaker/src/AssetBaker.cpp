#include "ixion/baker/AssetBaker.h"

#include "ixion/core/MathUtils.h"
#include "ixion/engine/AssetLoader.h"
#include "ixion/engine/Camera.h"
#include "ixion/engine/Light.h"
#include "ixion/engine/Material.h"
#include "ixion/engine/MeshComponent.h"
#include "ixion/engine/MeshOptimizer.h"
#include "ixion/engine/PakArchive.h"
#include "ixion/engine/Scene.h"
#include "ixion/engine/SceneSerializer.h"

#include <chrono>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace ixion::tools {
namespace {

void SetErr(std::string* outError, std::string_view msg) noexcept {
    if (outError != nullptr) {
        try {
            *outError = std::string(msg);
        } catch (...) {
        }
    }
}

bool ResolveGltfTextureImage(const GltfTextureAsset& tex,
                             const std::filesystem::path& baseDir,
                             ImageData& outImage,
                             std::string* outError) noexcept {
    if (tex.isEmbedded && tex.embeddedImage.IsValid()) {
        outImage = tex.embeddedImage;
        return true;
    }
    if (!tex.uriPath.empty()) {
        std::filesystem::path candidate(tex.uriPath);
        if (candidate.is_relative() && !baseDir.empty()) {
            candidate = baseDir / candidate;
        }
        return LoadImageFromFile(candidate, outImage, outError);
    }
    SetErr(outError, "glTF texture has neither embedded pixels nor a valid URI.");
    return false;
}

} // namespace

bool BakeGltfSceneToPak(const std::filesystem::path& inputGltf,
                        const std::filesystem::path& outputPak,
                        const SceneBakeOptions& options,
                        SceneBakeStats* outStats,
                        std::string* outError) noexcept {
    try {
        const auto startTime = std::chrono::steady_clock::now();

        GltfSceneData gltfScene{};
        if (!LoadGltfSceneFromFile(inputGltf, gltfScene, outError)) {
            return false;
        }

        const std::filesystem::path baseDir = inputGltf.has_parent_path() ? inputGltf.parent_path() : std::filesystem::path{};

        PakWriter      writer{};
        SceneBakeStats stats{};
        std::ostringstream manifest{};
        manifest.imbue(std::locale::classic());
        manifest << std::setprecision(9);
        manifest << "ixbake_version=1\n";
        manifest << "source=" << inputGltf.filename().string() << '\n';
        manifest << "target=" << ToString(options.target) << '\n';
        manifest << "colorAstcBlock=" << ToString(options.colorAstcBlock) << '\n';
        manifest << "normalAstcBlock=" << ToString(options.normalAstcBlock) << '\n';
        manifest << "maxTextureDim=" << options.maxTextureDim << '\n';

        // 1. Bake all primitive meshes -> meshes/prim_<N>.ixmesh (v2 with meshlets+LODs by default, or v1 legacy)
        struct BakedMeshManifestRecord {
            std::string path{};
            i32         materialIndex = -1;
            u32         version       = kIxMeshFormatVersionV1;
            u32         lods          = 1U;
            u32         meshlets      = 0U;
        };

        std::vector<BakedMeshManifestRecord> bakedMeshManifestEntries{};
        bakedMeshManifestEntries.reserve(gltfScene.primitives.size());
        for (usize i = 0U; i < gltfScene.primitives.size(); ++i) {
            const GltfPrimitiveAsset& prim = gltfScene.primitives[i];
            if (!prim.mesh.IsValid()) {
                continue;
            }
            stats.sourceRawBytes += prim.mesh.vertices.size() * sizeof(Vertex3D) +
                                    prim.mesh.indices.size() * sizeof(u32);

            std::vector<u8> meshBlob{};
            u32 meshVersion  = kIxMeshFormatVersionV1;
            u32 meshLodCount = 1U;
            u32 meshletCount = 0U;

            if (options.buildMeshletsAndLods) {
                OptimizedMeshData optimized{};
                std::string       optErr{};
                if (!BuildOptimizedMesh(prim.mesh, optimized, options.meshOptimizeOptions, &optErr)) {
                    SetErr(outError, optErr.empty() ? "BuildOptimizedMesh failed during offline bake." : optErr);
                    return false;
                }
                std::string blobErr{};
                if (!PakWriter::BuildOptimizedMeshBlob(optimized, meshBlob, &blobErr)) {
                    SetErr(outError, blobErr.empty() ? "PakWriter::BuildOptimizedMeshBlob failed." : blobErr);
                    return false;
                }
                meshVersion               = kIxMeshFormatVersionV2;
                meshLodCount              = optimized.GetLodCount();
                meshletCount              = optimized.GetTotalMeshletCount();
                ++stats.bakedMeshV2Count;
                stats.totalBakedLods     += meshLodCount;
                stats.totalBakedMeshlets += meshletCount;
            } else {
                if (!PakWriter::BuildMeshBlob(prim.mesh, meshBlob, outError)) {
                    return false;
                }
            }

            const std::string logicalPath = "meshes/prim_" + std::to_string(bakedMeshManifestEntries.size()) + ".ixmesh";
            if (!writer.AddEntry(logicalPath, IxPakAssetType::Mesh, meshBlob)) {
                SetErr(outError, "Failed to add mesh entry to PakWriter: " + logicalPath);
                return false;
            }
            bakedMeshManifestEntries.push_back(BakedMeshManifestRecord{
                logicalPath, prim.materialIndex, meshVersion, meshLodCount, meshletCount
            });
            ++stats.bakedMeshes;
        }

        manifest << "mesh_count=" << bakedMeshManifestEntries.size() << '\n';
        manifest << "material_count=" << gltfScene.materials.size() << '\n';
        for (usize i = 0U; i < bakedMeshManifestEntries.size(); ++i) {
            const BakedMeshManifestRecord& rec = bakedMeshManifestEntries[i];
            manifest << "mesh." << i << ".path=" << rec.path << '\n';
            manifest << "mesh." << i << ".material=" << rec.materialIndex << '\n';
            manifest << "mesh." << i << ".version=" << rec.version << '\n';
            manifest << "mesh." << i << ".lods=" << rec.lods << '\n';
            manifest << "mesh." << i << ".meshlets=" << rec.meshlets << '\n';
        }

        // 2. Decode source textures once so deduplication & ORM packing share decoded RGBA8 pixels
        std::vector<ImageData> decodedTextures(gltfScene.textures.size());
        std::vector<bool>      decodedValid(gltfScene.textures.size(), false);
        for (usize t = 0U; t < gltfScene.textures.size(); ++t) {
            std::string texErr{};
            if (ResolveGltfTextureImage(gltfScene.textures[t], baseDir, decodedTextures[t], &texErr)) {
                decodedValid[t] = true;
                stats.sourceRawBytes += decodedTextures[t].pixels.size();
            }
        }

        // Determine per-texture semantic from material bindings
        std::unordered_map<usize, TextureSemantic> textureSemantics{};
        for (const GltfMaterialAsset& mat : gltfScene.materials) {
            if (mat.baseColorTextureIndex >= 0) {
                textureSemantics.emplace(static_cast<usize>(mat.baseColorTextureIndex), TextureSemantic::BaseColorSrgb);
            }
            if (mat.emissiveTextureIndex >= 0) {
                textureSemantics.emplace(static_cast<usize>(mat.emissiveTextureIndex), TextureSemantic::EmissiveSrgb);
            }
            if (mat.normalTextureIndex >= 0) {
                textureSemantics.emplace(static_cast<usize>(mat.normalTextureIndex), TextureSemantic::NormalUnorm);
            }
            if (!options.packOrm) {
                if (mat.metallicRoughnessTextureIndex >= 0) {
                    textureSemantics.emplace(static_cast<usize>(mat.metallicRoughnessTextureIndex), TextureSemantic::OrmUnorm);
                }
                if (mat.occlusionTextureIndex >= 0) {
                    textureSemantics.emplace(static_cast<usize>(mat.occlusionTextureIndex), TextureSemantic::GenericUnorm);
                }
            }
        }

        // 3. Bake deduplicated scene textures -> textures/tex_<N>.ixtex
        std::vector<std::string> bakedTexturePaths(gltfScene.textures.size());
        for (usize t = 0U; t < gltfScene.textures.size(); ++t) {
            if (!decodedValid[t]) {
                continue;
            }
            TextureSemantic sem = TextureSemantic::BaseColorSrgb;
            if (const auto it = textureSemantics.find(t); it != textureSemantics.end()) {
                sem = it->second;
            }

            TextureBakeOptions texOpts{};
            texOpts.target          = options.target;
            texOpts.astcBlock       = (sem == TextureSemantic::NormalUnorm)
                                          ? options.normalAstcBlock
                                          : options.colorAstcBlock;
            texOpts.semantic        = sem;
            texOpts.maxDimension    = options.maxTextureDim;
            texOpts.generateMipmaps = true;
            texOpts.fastQuality     = options.fastQuality;

            std::vector<u8> texBlob{};
            if (!BakeImageToIxTexBlob(decodedTextures[t], texOpts, texBlob, outError)) {
                return false;
            }

            const std::string logicalPath = "textures/tex_" + std::to_string(t) + ".ixtex";
            if (!writer.AddEntry(logicalPath, IxPakAssetType::Texture, texBlob)) {
                SetErr(outError, "Failed to add texture entry to PakWriter: " + logicalPath);
                return false;
            }
            bakedTexturePaths[t] = logicalPath;
            manifest << "texture." << t << '=' << logicalPath << '\n';
            ++stats.bakedTextures;
        }

        // 4. Automatic ORM packing per material + deterministic material table in manifest.ixbake
        std::vector<std::string> bakedOrmPaths(gltfScene.materials.size());
        if (options.packOrm) {
            for (usize m = 0U; m < gltfScene.materials.size(); ++m) {
                const GltfMaterialAsset& mat = gltfScene.materials[m];
                const bool hasOcc = (mat.occlusionTextureIndex >= 0 &&
                                     static_cast<usize>(mat.occlusionTextureIndex) < decodedTextures.size() &&
                                     decodedValid[static_cast<usize>(mat.occlusionTextureIndex)]);
                const bool hasMr  = (mat.metallicRoughnessTextureIndex >= 0 &&
                                     static_cast<usize>(mat.metallicRoughnessTextureIndex) < decodedTextures.size() &&
                                     decodedValid[static_cast<usize>(mat.metallicRoughnessTextureIndex)]);

                if (!hasOcc && !hasMr) {
                    continue;
                }

                const ImageData* occPtr = hasOcc ? &decodedTextures[static_cast<usize>(mat.occlusionTextureIndex)] : nullptr;
                const ImageData* mrPtr  = hasMr ? &decodedTextures[static_cast<usize>(mat.metallicRoughnessTextureIndex)] : nullptr;

                const ImageData ormImg = PackOrmTexture(occPtr, mrPtr, mat.material.roughnessFactor, mat.material.metallicFactor);
                if (!ormImg.IsValid()) {
                    SetErr(outError, "Failed to pack ORM texture for material " + std::to_string(m));
                    return false;
                }

                TextureBakeOptions ormOpts{};
                ormOpts.target          = options.target;
                ormOpts.astcBlock       = options.colorAstcBlock;
                ormOpts.semantic        = TextureSemantic::OrmUnorm;
                ormOpts.maxDimension    = options.maxTextureDim;
                ormOpts.generateMipmaps = true;
                ormOpts.fastQuality     = options.fastQuality;

                std::vector<u8> ormBlob{};
                if (!BakeImageToIxTexBlob(ormImg, ormOpts, ormBlob, outError)) {
                    return false;
                }

                const std::string logicalPath = "textures/orm_" + std::to_string(m) + ".ixtex";
                if (!writer.AddEntry(logicalPath, IxPakAssetType::Texture, ormBlob)) {
                    SetErr(outError, "Failed to add ORM entry to PakWriter: " + logicalPath);
                    return false;
                }
                bakedOrmPaths[m] = logicalPath;
                manifest << "orm." << m << '=' << logicalPath << '\n';
                ++stats.packedOrmTextures;
                ++stats.bakedTextures;
            }
        }

        auto texPathOrEmpty = [&bakedTexturePaths](i32 idx) -> const std::string& {
            static const std::string kEmpty{};
            if (idx < 0 || static_cast<usize>(idx) >= bakedTexturePaths.size()) {
                return kEmpty;
            }
            return bakedTexturePaths[static_cast<usize>(idx)];
        };

        for (usize m = 0U; m < gltfScene.materials.size(); ++m) {
            const GltfMaterialAsset& gm  = gltfScene.materials[m];
            const MaterialData&      md  = gm.material;
            const std::string&       orm = bakedOrmPaths[m];
            const std::string&       mrPath  = !orm.empty() ? orm : texPathOrEmpty(gm.metallicRoughnessTextureIndex);
            const std::string&       occPath = !orm.empty() ? orm : texPathOrEmpty(gm.occlusionTextureIndex);

            manifest << "mat." << m << ".name=" << md.name << '\n';
            manifest << "mat." << m << ".base_color="
                     << md.baseColorFactor.x << ',' << md.baseColorFactor.y << ','
                     << md.baseColorFactor.z << ',' << md.baseColorFactor.w << '\n';
            manifest << "mat." << m << ".metallic=" << md.metallicFactor << '\n';
            manifest << "mat." << m << ".roughness=" << md.roughnessFactor << '\n';
            manifest << "mat." << m << ".emissive="
                     << md.emissiveFactor.x << ',' << md.emissiveFactor.y << ',' << md.emissiveFactor.z << '\n';
            manifest << "mat." << m << ".occlusion_strength=" << md.occlusionStrength << '\n';
            manifest << "mat." << m << ".alpha_mode=" << static_cast<u32>(md.alphaMode) << '\n';
            manifest << "mat." << m << ".alpha_cutoff=" << md.alphaCutoff << '\n';
            manifest << "mat." << m << ".double_sided=" << (md.doubleSided ? 1 : 0) << '\n';
            manifest << "mat." << m << ".base_color_tex=" << texPathOrEmpty(gm.baseColorTextureIndex) << '\n';
            manifest << "mat." << m << ".normal_tex=" << texPathOrEmpty(gm.normalTextureIndex) << '\n';
            manifest << "mat." << m << ".mr_tex=" << mrPath << '\n';
            if (!orm.empty()) {
                manifest << "mat." << m << ".orm_tex=" << orm << '\n';
            }
            manifest << "mat." << m << ".emissive_tex=" << texPathOrEmpty(gm.emissiveTextureIndex) << '\n';
            manifest << "mat." << m << ".occlusion_tex=" << occPath << '\n';
        }

        // 5. Optional embedded scene/main.ixscene and project.ixproj
        if (!options.embeddedSceneText.empty()) {
            const std::span<const u8> sceneSpan(
                reinterpret_cast<const u8*>(options.embeddedSceneText.data()),
                options.embeddedSceneText.size());
            if (!writer.AddEntry("scene/main.ixscene", IxPakAssetType::Scene, sceneSpan)) {
                SetErr(outError, "Failed to embed scene/main.ixscene in PakWriter.");
                return false;
            }
            manifest << "embedded_scene=scene/main.ixscene\n";
        }
        if (!options.embeddedProjectText.empty()) {
            const std::span<const u8> projSpan(
                reinterpret_cast<const u8*>(options.embeddedProjectText.data()),
                options.embeddedProjectText.size());
            if (!writer.AddEntry("project.ixproj", IxPakAssetType::Manifest, projSpan)) {
                SetErr(outError, "Failed to embed project.ixproj in PakWriter.");
                return false;
            }
            manifest << "embedded_project=project.ixproj\n";
        }

        // 6. Append manifest.ixbake and write final .pak
        const std::string manifestStr = manifest.str();
        const std::span<const u8> manifestSpan(
            reinterpret_cast<const u8*>(manifestStr.data()), manifestStr.size());
        if (!writer.AddEntry("manifest.ixbake", IxPakAssetType::Manifest, manifestSpan)) {
            SetErr(outError, "Failed to add manifest.ixbake to PakWriter.");
            return false;
        }

        if (!writer.WriteToFile(outputPak, outError)) {
            return false;
        }

        std::error_code ec{};
        const auto pakSize = std::filesystem::file_size(outputPak, ec);
        stats.bakedPakBytes = ec ? 0U : static_cast<usize>(pakSize);

        const auto endTime = std::chrono::steady_clock::now();
        stats.elapsedMs    = std::chrono::duration<f64, std::milli>(endTime - startTime).count();

        if (outStats != nullptr) {
            *outStats = stats;
        }
        if (outError != nullptr) {
            outError->clear();
        }
        return true;
    } catch (const std::exception& ex) {
        SetErr(outError, ex.what());
        return false;
    } catch (...) {
        SetErr(outError, "Unknown error in BakeGltfSceneToPak.");
        return false;
    }
}

bool BakeBuiltinValidationSceneToPak(const std::filesystem::path& outputPak,
                                     const SceneBakeOptions& options,
                                     SceneBakeStats* outStats,
                                     std::string* outError) noexcept {
    try {
        const auto startTime = std::chrono::steady_clock::now();

        // 1. Deterministic dense UV sphere (24x48, radius 0.5) -> .ixmesh v2 (4 LODs, 49 meshlets) or v1 legacy
        const MeshData sphere = CreateUvSphereMesh(24U, 48U, 0.5f);
        if (!sphere.IsValid()) {
            SetErr(outError, "BakeBuiltinValidationSceneToPak: failed to generate builtin UV sphere.");
            return false;
        }

        SceneBakeStats stats{};
        stats.sourceRawBytes += sphere.vertices.size() * sizeof(Vertex3D) +
                                sphere.indices.size() * sizeof(u32);

        std::vector<u8> meshBlob{};
        u32 meshVersion  = kIxMeshFormatVersionV1;
        u32 meshLodCount = 1U;
        u32 meshletCount = 0U;

        if (options.buildMeshletsAndLods) {
            OptimizedMeshData optimized{};
            std::string       optErr{};
            if (!BuildOptimizedMesh(sphere, optimized, options.meshOptimizeOptions, &optErr)) {
                SetErr(outError, optErr.empty() ? "BuildOptimizedMesh failed for builtin sphere." : optErr);
                return false;
            }
            std::string blobErr{};
            if (!PakWriter::BuildOptimizedMeshBlob(optimized, meshBlob, &blobErr)) {
                SetErr(outError, blobErr.empty() ? "PakWriter::BuildOptimizedMeshBlob failed for builtin sphere." : blobErr);
                return false;
            }
            meshVersion               = kIxMeshFormatVersionV2;
            meshLodCount              = optimized.GetLodCount();
            meshletCount              = optimized.GetTotalMeshletCount();
            ++stats.bakedMeshV2Count;
            stats.totalBakedLods     += meshLodCount;
            stats.totalBakedMeshlets += meshletCount;
        } else {
            if (!PakWriter::BuildMeshBlob(sphere, meshBlob, outError)) {
                return false;
            }
        }

        // 2. Deterministic 64x64 checkerboard albedo texture with full 7-level linear mipmap chain
        const ImageData checkerImg = CreateCheckerboardImage(64U, 64U, 8U);
        if (!checkerImg.IsValid()) {
            SetErr(outError, "BakeBuiltinValidationSceneToPak: failed to generate 64x64 checkerboard texture.");
            return false;
        }
        stats.sourceRawBytes += checkerImg.pixels.size();

        TextureBakeOptions texOpts{};
        texOpts.target          = options.target;
        texOpts.astcBlock       = options.colorAstcBlock;
        texOpts.semantic        = TextureSemantic::BaseColorSrgb;
        texOpts.maxDimension    = options.maxTextureDim;
        texOpts.generateMipmaps = true;
        texOpts.fastQuality     = options.fastQuality;

        std::vector<u8> texBlob{};
        if (!BakeImageToIxTexBlob(checkerImg, texOpts, texBlob, outError)) {
            return false;
        }

        // 3. Deterministic embedded scene/main.ixscene (MainCamera + Sun + ValidationSphere + AccentPointLight)
        Scene scene{};
        auto& reg = scene.GetRegistry();

        const Entity sphereEnt = scene.CreateEntity("ValidationSphere");
        reg.emplace<MeshComponent>(sphereEnt, MeshComponent{1U, 1U, sphere.localBounds, true});

        const Entity sunEnt = scene.CreateEntity("SunDirectionalLight");
        reg.get<TransformComponent>(sunEnt).local.rotation = Quat(Vec3{-0.85f, 0.65f, 0.0f});
        LightComponent sunLight{};
        sunLight.type        = LightType::Directional;
        sunLight.color       = Vec3{1.0f, 0.96f, 0.90f};
        sunLight.intensity   = 3.2f;
        sunLight.castShadows = true;
        sunLight.enabled     = true;
        reg.emplace<LightComponent>(sunEnt, sunLight);

        const Entity accentEnt = scene.CreateEntity("AccentPointLight");
        reg.get<TransformComponent>(accentEnt).local.position = Vec3{1.8f, 1.2f, 1.5f};
        LightComponent accentLight{};
        accentLight.type        = LightType::Point;
        accentLight.color       = Vec3{1.0f, 0.72f, 0.42f};
        accentLight.intensity   = 5.0f;
        accentLight.range       = 8.0f;
        accentLight.castShadows = false;
        accentLight.enabled     = true;
        reg.emplace<LightComponent>(accentEnt, accentLight);

        const Entity camEnt = scene.CreateEntity("MainCamera");
        auto& camTr = reg.get<TransformComponent>(camEnt);
        camTr.local.position = Vec3{0.0f, 0.35f, 2.6f};
        camTr.local.rotation = Quat(Vec3{-std::atan2(0.35f, 2.6f), 0.0f, 0.0f});
        CameraComponent camComp{};
        (void)camComp.camera.SetPerspective(math::ToRadians(55.0f), 16.0f / 9.0f, 0.1f, 200.0f);
        camComp.isPrimary = true;
        reg.emplace<CameraComponent>(camEnt, camComp);

        scene.UpdateWorldTransforms();

        SceneSerializationMetadata sceneMeta{};
        sceneMeta.proceduralPreset = "none";

        std::string sceneText{};
        if (!SerializeSceneToString(scene, sceneText, &sceneMeta, outError)) {
            return false;
        }

        // 4. Assemble manifest.ixbake and write final .pak
        PakWriter writer{};
        if (!writer.AddEntry("meshes/prim_0.ixmesh", IxPakAssetType::Mesh, meshBlob)) {
            SetErr(outError, "Failed to add meshes/prim_0.ixmesh to PakWriter.");
            return false;
        }
        ++stats.bakedMeshes;

        if (!writer.AddEntry("textures/tex_0.ixtex", IxPakAssetType::Texture, texBlob)) {
            SetErr(outError, "Failed to add textures/tex_0.ixtex to PakWriter.");
            return false;
        }
        ++stats.bakedTextures;

        const std::span<const u8> sceneSpan(
            reinterpret_cast<const u8*>(sceneText.data()), sceneText.size());
        if (!writer.AddEntry("scene/main.ixscene", IxPakAssetType::Scene, sceneSpan)) {
            SetErr(outError, "Failed to add scene/main.ixscene to PakWriter.");
            return false;
        }

        std::ostringstream manifest{};
        manifest.imbue(std::locale::classic());
        manifest << std::setprecision(9);
        manifest << "ixbake_version=1\n";
        manifest << "source=builtin-sphere\n";
        manifest << "target=" << ToString(options.target) << '\n';
        manifest << "colorAstcBlock=" << ToString(options.colorAstcBlock) << '\n';
        manifest << "normalAstcBlock=" << ToString(options.normalAstcBlock) << '\n';
        manifest << "maxTextureDim=" << options.maxTextureDim << '\n';
        manifest << "mesh_count=1\n";
        manifest << "material_count=1\n";
        manifest << "mesh.0.path=meshes/prim_0.ixmesh\n";
        manifest << "mesh.0.material=0\n";
        manifest << "mesh.0.version=" << meshVersion << '\n';
        manifest << "mesh.0.lods=" << meshLodCount << '\n';
        manifest << "mesh.0.meshlets=" << meshletCount << '\n';
        manifest << "texture.0=textures/tex_0.ixtex\n";
        manifest << "mat.0.name=BuiltinCheckerPbr\n";
        manifest << "mat.0.base_color=1,1,1,1\n";
        manifest << "mat.0.metallic=0.15\n";
        manifest << "mat.0.roughness=0.45\n";
        manifest << "mat.0.emissive=0,0,0\n";
        manifest << "mat.0.occlusion_strength=1\n";
        manifest << "mat.0.alpha_mode=0\n";
        manifest << "mat.0.alpha_cutoff=0.5\n";
        manifest << "mat.0.double_sided=0\n";
        manifest << "mat.0.base_color_tex=textures/tex_0.ixtex\n";
        manifest << "mat.0.normal_tex=\n";
        manifest << "mat.0.mr_tex=\n";
        manifest << "mat.0.emissive_tex=\n";
        manifest << "mat.0.occlusion_tex=\n";
        manifest << "embedded_scene=scene/main.ixscene\n";

        const std::string manifestStr = manifest.str();
        const std::span<const u8> manifestSpan(
            reinterpret_cast<const u8*>(manifestStr.data()), manifestStr.size());
        if (!writer.AddEntry("manifest.ixbake", IxPakAssetType::Manifest, manifestSpan)) {
            SetErr(outError, "Failed to add manifest.ixbake to PakWriter.");
            return false;
        }

        if (!writer.WriteToFile(outputPak, outError)) {
            return false;
        }

        std::error_code ec{};
        const auto pakSize = std::filesystem::file_size(outputPak, ec);
        stats.bakedPakBytes = ec ? 0U : static_cast<usize>(pakSize);

        const auto endTime = std::chrono::steady_clock::now();
        stats.elapsedMs    = std::chrono::duration<f64, std::milli>(endTime - startTime).count();

        if (outStats != nullptr) {
            *outStats = stats;
        }
        if (outError != nullptr) {
            outError->clear();
        }
        return true;
    } catch (const std::exception& ex) {
        SetErr(outError, ex.what());
        return false;
    } catch (...) {
        SetErr(outError, "Unknown error in BakeBuiltinValidationSceneToPak.");
        return false;
    }
}

bool BakeImageFileToPak(const std::filesystem::path& inputImage,
                        const std::filesystem::path& outputPak,
                        const TextureBakeOptions& options,
                        std::string* outError) noexcept {
    try {
        ImageData img{};
        if (!LoadImageFromFile(inputImage, img, outError)) {
            return false;
        }

        std::vector<u8> texBlob{};
        if (!BakeImageToIxTexBlob(img, options, texBlob, outError)) {
            return false;
        }

        PakWriter writer{};
        const std::string texLogicalPath = "textures/" + inputImage.stem().string() + ".ixtex";
        if (!writer.AddEntry(texLogicalPath, IxPakAssetType::Texture, texBlob)) {
            SetErr(outError, "Failed to add baked texture entry to PakWriter.");
            return false;
        }

        std::ostringstream manifest{};
        manifest << "ixbake_version=1\n";
        manifest << "source=" << inputImage.filename().string() << '\n';
        manifest << "target=" << ToString(options.target) << '\n';
        manifest << "texture.0=" << texLogicalPath << '\n';
        const std::string manifestStr = manifest.str();
        const std::span<const u8> manifestSpan(
            reinterpret_cast<const u8*>(manifestStr.data()), manifestStr.size());
        (void)writer.AddEntry("manifest.ixbake", IxPakAssetType::Manifest, manifestSpan);

        return writer.WriteToFile(outputPak, outError);
    } catch (const std::exception& ex) {
        SetErr(outError, ex.what());
        return false;
    } catch (...) {
        SetErr(outError, "Unknown error in BakeImageFileToPak.");
        return false;
    }
}

bool InspectPakFile(const std::filesystem::path& pakPath,
                    std::string& outReport,
                    std::string* outError) noexcept {
    try {
        PakArchive archive{};
        if (!archive.Open(pakPath, outError)) {
            return false;
        }

        std::ostringstream oss{};
        oss.imbue(std::locale::classic());
        oss << "Ixion PAK Archive: " << pakPath.string() << '\n';
        oss << "Entries: " << archive.GetEntryCount() << '\n';

        for (u32 i = 0U; i < archive.GetEntryCount(); ++i) {
            PakEntryView entry{};
            if (!archive.GetEntry(i, entry)) {
                continue;
            }
            oss << "  [" << i << "] " << entry.logicalPath
                << " | type=" << ToString(entry.assetType)
                << " | bytes=" << entry.bytes.size();

            if (entry.assetType == IxPakAssetType::Mesh) {
                BakedMeshView mesh{};
                if (PakArchive::ParseMeshView(entry.bytes, mesh)) {
                    if (mesh.HasMeshletsAndLods()) {
                        oss << " | v2 | verts=" << mesh.vertices.size()
                            << " tris=" << (mesh.lods[0].indexCount / 3U)
                            << " lods=" << mesh.lods.size()
                            << " meshlets=" << mesh.meshlets.size();
                    } else {
                        oss << " | v1 | verts=" << mesh.vertices.size()
                            << " tris=" << (mesh.indices.size() / 3U);
                    }
                }
            } else if (entry.assetType == IxPakAssetType::Texture) {
                BakedTextureView tex{};
                if (PakArchive::ParseTextureView(entry.bytes, tex)) {
                    oss << " | format=" << ToString(tex.pixelFormat)
                        << " | dim=" << tex.width << 'x' << tex.height
                        << " | mips=" << tex.mipCount;
                }
            }
            oss << '\n';
        }

        outReport = oss.str();
        if (outError != nullptr) {
            outError->clear();
        }
        return true;
    } catch (const std::exception& ex) {
        SetErr(outError, ex.what());
        return false;
    } catch (...) {
        SetErr(outError, "Unknown error in InspectPakFile.");
        return false;
    }
}

} // namespace ixion::tools
