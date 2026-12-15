#include "ixion/engine/AssetLoader.h"

#if defined(_MSC_VER)
    #pragma warning(push, 0)
#elif defined(__GNUC__) || defined(__clang__)
    #pragma GCC diagnostic push
    #pragma GCC diagnostic ignored "-Wall"
    #pragma GCC diagnostic ignored "-Wextra"
    #pragma GCC diagnostic ignored "-Wpedantic"
#endif

#include <cgltf.h>
#include <glm/geometric.hpp>
#include <stb_image.h>

#if defined(_MSC_VER)
    #pragma warning(pop)
#elif defined(__GNUC__) || defined(__clang__)
    #pragma GCC diagnostic pop
#endif

#include <cstring>
#include <fstream>
#include <limits>

namespace ixion {
namespace {

void SetError(std::string* outError, const char* message) noexcept {
    if (outError != nullptr) {
        try {
            *outError = (message != nullptr) ? message : "Unknown asset loader error";
        } catch (...) {
        }
    }
}

void ClearError(std::string* outError) noexcept {
    if (outError != nullptr) {
        outError->clear();
    }
}

struct StbiImageGuard {
    u8* ptr = nullptr;

    StbiImageGuard() = default;
    explicit StbiImageGuard(u8* p) noexcept : ptr(p) {}

    ~StbiImageGuard() {
        if (ptr != nullptr) {
            stbi_image_free(ptr);
        }
    }

    StbiImageGuard(const StbiImageGuard&) = delete;
    StbiImageGuard& operator=(const StbiImageGuard&) = delete;
};

struct CgltfDataGuard {
    cgltf_data* ptr = nullptr;

    CgltfDataGuard() = default;

    ~CgltfDataGuard() {
        if (ptr != nullptr) {
            cgltf_free(ptr);
        }
    }

    CgltfDataGuard(const CgltfDataGuard&) = delete;
    CgltfDataGuard& operator=(const CgltfDataGuard&) = delete;
};

const char* CgltfResultToString(cgltf_result res) noexcept {
    switch (res) {
        case cgltf_result_success:         return "success";
        case cgltf_result_data_too_short:  return "data too short";
        case cgltf_result_unknown_format:  return "unknown format";
        case cgltf_result_invalid_json:    return "invalid JSON";
        case cgltf_result_invalid_gltf:    return "invalid glTF";
        case cgltf_result_invalid_options: return "invalid options";
        case cgltf_result_file_not_found:  return "file not found";
        case cgltf_result_io_error:        return "I/O error";
        case cgltf_result_out_of_memory:   return "out of memory";
        case cgltf_result_legacy_gltf:     return "legacy glTF 1.0 not supported";
        default:                           return "unknown cgltf error";
    }
}

std::string ResolveTextureViewUri(const cgltf_texture_view& view,
                                  const std::filesystem::path& baseDir) {
    if (view.texture == nullptr ||
        view.texture->image == nullptr ||
        view.texture->image->uri == nullptr) {
        return {};
    }
    const char* uri = view.texture->image->uri;
    if (uri[0] == '\0' || std::strncmp(uri, "data:", 5) == 0) {
        return {};
    }
    const std::filesystem::path resolved =
        baseDir.empty()
            ? std::filesystem::path(uri).lexically_normal()
            : (baseDir / std::filesystem::path(uri)).lexically_normal();
    return resolved.generic_string();
}

bool ExtractFirstTrianglePrimitive(const cgltf_data* data,
                                   const std::filesystem::path& baseDir,
                                   MeshData& outMesh,
                                   std::string* outError,
                                   MaterialData* outMaterial) {
    if (data == nullptr || data->meshes_count == 0) {
        SetError(outError, "glTF asset contains no meshes.");
        return false;
    }

    const cgltf_mesh*      foundMesh = nullptr;
    const cgltf_primitive* foundPrim = nullptr;
    for (cgltf_size m = 0; m < data->meshes_count && foundPrim == nullptr; ++m) {
        const cgltf_mesh& mesh = data->meshes[m];
        for (cgltf_size p = 0; p < mesh.primitives_count; ++p) {
            if (mesh.primitives[p].type == cgltf_primitive_type_triangles) {
                foundMesh = &mesh;
                foundPrim = &mesh.primitives[p];
                break;
            }
        }
    }

    if (foundMesh == nullptr || foundPrim == nullptr) {
        SetError(outError, "glTF asset contains no triangle primitives.");
        return false;
    }

    const cgltf_accessor* posAccessor  = nullptr;
    const cgltf_accessor* normAccessor = nullptr;
    const cgltf_accessor* uvAccessor   = nullptr;
    const cgltf_accessor* tanAccessor  = nullptr;

    for (cgltf_size a = 0; a < foundPrim->attributes_count; ++a) {
        const cgltf_attribute& attr = foundPrim->attributes[a];
        if (attr.type == cgltf_attribute_type_position && posAccessor == nullptr) {
            posAccessor = attr.data;
        } else if (attr.type == cgltf_attribute_type_normal && normAccessor == nullptr) {
            normAccessor = attr.data;
        } else if (attr.type == cgltf_attribute_type_texcoord && attr.index == 0 && uvAccessor == nullptr) {
            uvAccessor = attr.data;
        } else if (attr.type == cgltf_attribute_type_tangent && tanAccessor == nullptr) {
            tanAccessor = attr.data;
        }
    }

    if (posAccessor == nullptr || posAccessor->count == 0) {
        SetError(outError, "glTF triangle primitive is missing a non-empty POSITION attribute.");
        return false;
    }
    if (posAccessor->count > static_cast<cgltf_size>(std::numeric_limits<u32>::max())) {
        SetError(outError, "glTF primitive vertex count exceeds u32 index range.");
        return false;
    }

    const usize vertexCount = static_cast<usize>(posAccessor->count);
    MeshData    meshData{};
    meshData.name = (foundMesh->name != nullptr && foundMesh->name[0] != '\0')
                        ? std::string(foundMesh->name)
                        : std::string("gltf_mesh");
    meshData.vertices.resize(vertexCount);

    const bool hasNormals  = (normAccessor != nullptr && normAccessor->count == posAccessor->count);
    const bool hasUvs      = (uvAccessor != nullptr && uvAccessor->count == posAccessor->count);
    const bool hasTangents = (tanAccessor != nullptr && tanAccessor->count == posAccessor->count);

    for (usize i = 0; i < vertexCount; ++i) {
        Vertex3D& v = meshData.vertices[i];

        f32 pos[3] = {0.0f, 0.0f, 0.0f};
        if (!cgltf_accessor_read_float(posAccessor, i, pos, 3)) {
            SetError(outError, "Failed to read POSITION attribute from glTF accessor.");
            return false;
        }
        v.position = Vec3{pos[0], pos[1], pos[2]};
        meshData.localBounds.Expand(v.position);

        if (hasNormals) {
            f32 n[3] = {0.0f, 1.0f, 0.0f};
            if (cgltf_accessor_read_float(normAccessor, i, n, 3)) {
                const Vec3 nv{n[0], n[1], n[2]};
                const f32  len = glm::length(nv);
                v.normal       = (len > kEpsilon) ? (nv / len) : Vec3{0.0f, 1.0f, 0.0f};
            }
        }

        if (hasUvs) {
            f32 uv[2] = {0.0f, 0.0f};
            if (cgltf_accessor_read_float(uvAccessor, i, uv, 2)) {
                v.uv = Vec2{uv[0], uv[1]};
            }
        }

        if (hasTangents) {
            f32 t[4] = {1.0f, 0.0f, 0.0f, 1.0f};
            if (cgltf_accessor_read_float(tanAccessor, i, t, 4)) {
                v.tangent = Vec4{t[0], t[1], t[2], t[3]};
            }
        }
    }

    if (foundPrim->indices != nullptr) {
        const cgltf_size indexCount = foundPrim->indices->count;
        if (indexCount == 0 || (indexCount % 3U) != 0U) {
            SetError(outError, "glTF triangle primitive has invalid index count.");
            return false;
        }
        meshData.indices.resize(static_cast<usize>(indexCount));
        for (cgltf_size i = 0; i < indexCount; ++i) {
            const cgltf_size idx = cgltf_accessor_read_index(foundPrim->indices, i);
            if (idx >= posAccessor->count) {
                SetError(outError, "glTF primitive index out of vertex bounds.");
                return false;
            }
            meshData.indices[static_cast<usize>(i)] = static_cast<u32>(idx);
        }
    } else {
        if ((vertexCount % 3U) != 0U) {
            SetError(outError, "Non-indexed glTF triangle primitive vertex count is not a multiple of 3.");
            return false;
        }
        meshData.indices.resize(vertexCount);
        for (usize i = 0; i < vertexCount; ++i) {
            meshData.indices[i] = static_cast<u32>(i);
        }
    }

    // Generate CCW flat triangle normals when NORMAL attribute is absent
    if (!hasNormals) {
        for (auto& v : meshData.vertices) {
            v.normal = Vec3{0.0f, 0.0f, 0.0f};
        }
        for (usize t = 0; t + 2U < meshData.indices.size(); t += 3U) {
            const u32   i0    = meshData.indices[t + 0U];
            const u32   i1    = meshData.indices[t + 1U];
            const u32   i2    = meshData.indices[t + 2U];
            const Vec3& p0    = meshData.vertices[i0].position;
            const Vec3& p1    = meshData.vertices[i1].position;
            const Vec3& p2    = meshData.vertices[i2].position;
            const Vec3  faceN = glm::cross(p1 - p0, p2 - p0);
            meshData.vertices[i0].normal += faceN;
            meshData.vertices[i1].normal += faceN;
            meshData.vertices[i2].normal += faceN;
        }
        for (auto& v : meshData.vertices) {
            const f32 len = glm::length(v.normal);
            v.normal      = (len > kEpsilon) ? (v.normal / len) : Vec3{0.0f, 1.0f, 0.0f};
        }
    }

    // Resolve relative baseColorTexturePath & optional MaterialData from glTF material
    if (foundPrim->material != nullptr) {
        const cgltf_material* mat = foundPrim->material;
        if (mat->has_pbr_metallic_roughness) {
            meshData.baseColorTexturePath =
                ResolveTextureViewUri(mat->pbr_metallic_roughness.base_color_texture, baseDir);
        }

        if (outMaterial != nullptr) {
            MaterialData matData{};
            if (mat->name != nullptr && mat->name[0] != '\0') {
                matData.name = mat->name;
            }
            matData.doubleSided = (mat->double_sided != 0);
            switch (mat->alpha_mode) {
                case cgltf_alpha_mode_mask:  matData.alphaMode = MaterialAlphaMode::Mask; break;
                case cgltf_alpha_mode_blend: matData.alphaMode = MaterialAlphaMode::Blend; break;
                case cgltf_alpha_mode_opaque:
                default:                     matData.alphaMode = MaterialAlphaMode::Opaque; break;
            }
            matData.alphaCutoff    = mat->alpha_cutoff;
            matData.emissiveFactor = Vec3{mat->emissive_factor[0], mat->emissive_factor[1], mat->emissive_factor[2]};

            if (mat->has_pbr_metallic_roughness) {
                const auto& pbr = mat->pbr_metallic_roughness;
                matData.baseColorFactor = Vec4{
                    pbr.base_color_factor[0],
                    pbr.base_color_factor[1],
                    pbr.base_color_factor[2],
                    pbr.base_color_factor[3]
                };
                matData.metallicFactor               = pbr.metallic_factor;
                matData.roughnessFactor              = pbr.roughness_factor;
                matData.baseColorTexturePath         = meshData.baseColorTexturePath;
                matData.metallicRoughnessTexturePath = ResolveTextureViewUri(pbr.metallic_roughness_texture, baseDir);
            }

            matData.normalTexturePath   = ResolveTextureViewUri(mat->normal_texture, baseDir);
            matData.emissiveTexturePath = ResolveTextureViewUri(mat->emissive_texture, baseDir);
            matData.Sanitize();
            *outMaterial = std::move(matData);
        }
    } else if (outMaterial != nullptr) {
        outMaterial->Sanitize();
    }

    outMesh = std::move(meshData);
    return true;
}

} // namespace

MeshData CreateUnitCubeMesh() noexcept {
    MeshData mesh{};
    try {
        mesh.name = "UnitCube";
        mesh.vertices.reserve(24);
        mesh.indices.reserve(36);

        const auto addFace = [&mesh](const Vec3& p0,
                                     const Vec3& p1,
                                     const Vec3& p2,
                                     const Vec3& p3,
                                     const Vec3& normal,
                                     const Vec4& tangent) {
            const u32 base = static_cast<u32>(mesh.vertices.size());
            // glTF 2.0 / Vulkan UV convention: (0,0) top-left, (1,1) bottom-right
            mesh.vertices.push_back(Vertex3D{p0, normal, Vec2{0.0f, 1.0f}, tangent});
            mesh.vertices.push_back(Vertex3D{p1, normal, Vec2{1.0f, 1.0f}, tangent});
            mesh.vertices.push_back(Vertex3D{p2, normal, Vec2{1.0f, 0.0f}, tangent});
            mesh.vertices.push_back(Vertex3D{p3, normal, Vec2{0.0f, 0.0f}, tangent});

            // Strict CCW outward triangles
            mesh.indices.push_back(base + 0U);
            mesh.indices.push_back(base + 1U);
            mesh.indices.push_back(base + 2U);
            mesh.indices.push_back(base + 0U);
            mesh.indices.push_back(base + 2U);
            mesh.indices.push_back(base + 3U);
        };

        // +Z (Front)
        addFace({-0.5f, -0.5f,  0.5f}, { 0.5f, -0.5f,  0.5f}, { 0.5f,  0.5f,  0.5f}, {-0.5f,  0.5f,  0.5f},
                { 0.0f,  0.0f,  1.0f}, { 1.0f,  0.0f,  0.0f, 1.0f});
        // -Z (Back)
        addFace({ 0.5f, -0.5f, -0.5f}, {-0.5f, -0.5f, -0.5f}, {-0.5f,  0.5f, -0.5f}, { 0.5f,  0.5f, -0.5f},
                { 0.0f,  0.0f, -1.0f}, {-1.0f,  0.0f,  0.0f, 1.0f});
        // +X (Right)
        addFace({ 0.5f, -0.5f,  0.5f}, { 0.5f, -0.5f, -0.5f}, { 0.5f,  0.5f, -0.5f}, { 0.5f,  0.5f,  0.5f},
                { 1.0f,  0.0f,  0.0f}, { 0.0f,  0.0f, -1.0f, 1.0f});
        // -X (Left)
        addFace({-0.5f, -0.5f, -0.5f}, {-0.5f, -0.5f,  0.5f}, {-0.5f,  0.5f,  0.5f}, {-0.5f,  0.5f, -0.5f},
                {-1.0f,  0.0f,  0.0f}, { 0.0f,  0.0f,  1.0f, 1.0f});
        // +Y (Top)
        addFace({-0.5f,  0.5f,  0.5f}, { 0.5f,  0.5f,  0.5f}, { 0.5f,  0.5f, -0.5f}, {-0.5f,  0.5f, -0.5f},
                { 0.0f,  1.0f,  0.0f}, { 1.0f,  0.0f,  0.0f, 1.0f});
        // -Y (Bottom)
        addFace({-0.5f, -0.5f, -0.5f}, { 0.5f, -0.5f, -0.5f}, { 0.5f, -0.5f,  0.5f}, {-0.5f, -0.5f,  0.5f},
                { 0.0f, -1.0f,  0.0f}, { 1.0f,  0.0f,  0.0f, 1.0f});

        for (const auto& v : mesh.vertices) {
            mesh.localBounds.Expand(v.position);
        }
    } catch (...) {
        return MeshData{};
    }
    return mesh;
}

bool LoadImageFromMemory(std::span<const u8> encodedBytes,
                         ImageData& outImage,
                         std::string* outError) noexcept {
    outImage = ImageData{};
    ClearError(outError);

    try {
        if (encodedBytes.empty()) {
            SetError(outError, "Image memory buffer is empty.");
            return false;
        }
        if (encodedBytes.size() > static_cast<usize>(std::numeric_limits<int>::max())) {
            SetError(outError, "Image memory buffer exceeds stb_image size limit.");
            return false;
        }

        // Keep (0, 0) at top-left to match glTF 2.0 and Vulkan texture coordinates
        stbi_set_flip_vertically_on_load(0);

        int width       = 0;
        int height      = 0;
        int srcChannels = 0;

        StbiImageGuard guard{
            stbi_load_from_memory(encodedBytes.data(),
                                  static_cast<int>(encodedBytes.size()),
                                  &width,
                                  &height,
                                  &srcChannels,
                                  STBI_rgb_alpha)
        };
        if (guard.ptr == nullptr || width <= 0 || height <= 0) {
            const char* reason = stbi_failure_reason();
            SetError(outError, (reason != nullptr) ? reason : "Failed to decode image from memory.");
            return false;
        }

        const u64 pixelCount = static_cast<u64>(width) * static_cast<u64>(height);
        if (pixelCount > (static_cast<u64>(std::numeric_limits<usize>::max()) / 4ULL)) {
            SetError(outError, "Decoded image byte size overflow.");
            return false;
        }
        const usize byteCount = static_cast<usize>(pixelCount) * 4ULL;

        outImage.width    = static_cast<u32>(width);
        outImage.height   = static_cast<u32>(height);
        outImage.channels = 4U;
        outImage.pixels.resize(byteCount);
        std::memcpy(outImage.pixels.data(), guard.ptr, byteCount);
        return true;
    } catch (...) {
        outImage = ImageData{};
        SetError(outError, "Unexpected exception while decoding image from memory.");
        return false;
    }
}

bool LoadImageFromFile(const std::filesystem::path& path,
                       ImageData& outImage,
                       std::string* outError) noexcept {
    outImage = ImageData{};
    ClearError(outError);

    try {
        std::error_code ec{};
        if (path.empty() || !std::filesystem::is_regular_file(path, ec) || ec) {
            SetError(outError, "Image file does not exist or is not a regular file.");
            return false;
        }

        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file.is_open()) {
            SetError(outError, "Failed to open image file for reading.");
            return false;
        }

        const std::streamsize fileSize = file.tellg();
        if (fileSize <= 0) {
            SetError(outError, "Image file is empty.");
            return false;
        }

        std::vector<u8> bytes(static_cast<usize>(fileSize));
        file.seekg(0, std::ios::beg);
        if (!file.read(reinterpret_cast<char*>(bytes.data()), fileSize)) {
            SetError(outError, "Failed to read image file contents.");
            return false;
        }

        return LoadImageFromMemory(bytes, outImage, outError);
    } catch (...) {
        outImage = ImageData{};
        SetError(outError, "Unexpected exception while loading image from file.");
        return false;
    }
}

bool LoadGltfMeshFromMemory(std::span<const u8> gltfBytes,
                            const std::filesystem::path& baseDir,
                            MeshData& outMesh,
                            std::string* outError,
                            MaterialData* outMaterial) noexcept {
    outMesh = MeshData{};
    if (outMaterial != nullptr) {
        *outMaterial = MaterialData{};
    }
    ClearError(outError);

    try {
        if (gltfBytes.empty()) {
            SetError(outError, "glTF memory buffer is empty.");
            return false;
        }

        cgltf_options  options{};
        CgltfDataGuard guard{};

        const cgltf_result parseRes = cgltf_parse(&options, gltfBytes.data(), gltfBytes.size(), &guard.ptr);
        if (parseRes != cgltf_result_success || guard.ptr == nullptr) {
            SetError(outError, CgltfResultToString(parseRes));
            return false;
        }

        const std::string loadPath = baseDir.empty()
                                         ? std::string{}
                                         : (baseDir / "memory.gltf").string();
        const cgltf_result bufRes = cgltf_load_buffers(&options,
                                                       guard.ptr,
                                                       loadPath.empty() ? nullptr : loadPath.c_str());
        if (bufRes != cgltf_result_success) {
            SetError(outError, CgltfResultToString(bufRes));
            return false;
        }

        const cgltf_result valRes = cgltf_validate(guard.ptr);
        if (valRes != cgltf_result_success) {
            SetError(outError, CgltfResultToString(valRes));
            return false;
        }

        return ExtractFirstTrianglePrimitive(guard.ptr, baseDir, outMesh, outError, outMaterial);
    } catch (...) {
        outMesh = MeshData{};
        if (outMaterial != nullptr) {
            *outMaterial = MaterialData{};
        }
        SetError(outError, "Unexpected exception while loading glTF mesh from memory.");
        return false;
    }
}

bool LoadGltfMeshFromFile(const std::filesystem::path& path,
                          MeshData& outMesh,
                          std::string* outError,
                          MaterialData* outMaterial) noexcept {
    outMesh = MeshData{};
    if (outMaterial != nullptr) {
        *outMaterial = MaterialData{};
    }
    ClearError(outError);

    try {
        std::error_code ec{};
        if (path.empty() || !std::filesystem::is_regular_file(path, ec) || ec) {
            SetError(outError, "glTF file does not exist or is not a regular file.");
            return false;
        }

        cgltf_options  options{};
        CgltfDataGuard guard{};

        const std::string  pathStr  = path.string();
        const cgltf_result parseRes = cgltf_parse_file(&options, pathStr.c_str(), &guard.ptr);
        if (parseRes != cgltf_result_success || guard.ptr == nullptr) {
            SetError(outError, CgltfResultToString(parseRes));
            return false;
        }

        const cgltf_result bufRes = cgltf_load_buffers(&options, guard.ptr, pathStr.c_str());
        if (bufRes != cgltf_result_success) {
            SetError(outError, CgltfResultToString(bufRes));
            return false;
        }

        const cgltf_result valRes = cgltf_validate(guard.ptr);
        if (valRes != cgltf_result_success) {
            SetError(outError, CgltfResultToString(valRes));
            return false;
        }

        return ExtractFirstTrianglePrimitive(guard.ptr, path.parent_path(), outMesh, outError, outMaterial);
    } catch (...) {
        outMesh = MeshData{};
        if (outMaterial != nullptr) {
            *outMaterial = MaterialData{};
        }
        SetError(outError, "Unexpected exception while loading glTF mesh from file.");
        return false;
    }
}

} // namespace ixion
