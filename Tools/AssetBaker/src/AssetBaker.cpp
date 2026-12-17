#include "ixion/baker/AssetBaker.h"

#include "ixion/engine/AssetLoader.h"
#include "ixion/engine/PakArchive.h"

#include <chrono>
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

        // 1. Bake all primitive meshes -> meshes/prim_<N>.ixmesh
        std::vector<std::pair<std::string, i32>> bakedMeshManifestEntries{};
        bakedMeshManifestEntries.reserve(gltfScene.primitives.size());
        for (usize i = 0U; i < gltfScene.primitives.size(); ++i) {
            const GltfPrimitiveAsset& prim = gltfScene.primitives[i];
            if (!prim.mesh.IsValid()) {
                continue;
            }
            stats.sourceRawBytes += prim.mesh.vertices.size() * sizeof(Vertex3D) +
                                    prim.mesh.indices.size() * sizeof(u32);

            std::vector<u8> meshBlob{};
            if (!PakWriter::BuildMeshBlob(prim.mesh, meshBlob, outError)) {
                return false;
            }

            const std::string logicalPath = "meshes/prim_" + std::to_string(bakedMeshManifestEntries.size()) + ".ixmesh";
            if (!writer.AddEntry(logicalPath, IxPakAssetType::Mesh, meshBlob)) {
                SetErr(outError, "Failed to add mesh entry to PakWriter: " + logicalPath);
                return false;
            }
            bakedMeshManifestEntries.emplace_back(logicalPath, prim.materialIndex);
            ++stats.bakedMeshes;
        }

        manifest << "mesh_count=" << bakedMeshManifestEntries.size() << '\n';
        manifest << "material_count=" << gltfScene.materials.size() << '\n';
        for (usize i = 0U; i < bakedMeshManifestEntries.size(); ++i) {
            manifest << "mesh." << i << ".path=" << bakedMeshManifestEntries[i].first << '\n';
            manifest << "mesh." << i << ".material=" << bakedMeshManifestEntries[i].second << '\n';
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
                    oss << " | verts=" << mesh.vertices.size()
                        << " | indices=" << mesh.indices.size();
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
