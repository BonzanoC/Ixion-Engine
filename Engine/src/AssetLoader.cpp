#include "ixion/engine/AssetLoader.h"
#include "ixion/core/MathUtils.h"
#include "ixion/engine/MeshComponent.h"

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
#include <glm/gtc/quaternion.hpp>
#include <glm/matrix.hpp>
#include <stb_image.h>

#if defined(_MSC_VER)
    #pragma warning(pop)
#elif defined(__GNUC__) || defined(__clang__)
    #pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <unordered_map>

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

struct StbiFloatImageGuard {
    f32* ptr = nullptr;

    StbiFloatImageGuard() = default;
    explicit StbiFloatImageGuard(f32* p) noexcept : ptr(p) {}

    ~StbiFloatImageGuard() {
        if (ptr != nullptr) {
            stbi_image_free(ptr);
        }
    }

    StbiFloatImageGuard(const StbiFloatImageGuard&) = delete;
    StbiFloatImageGuard& operator=(const StbiFloatImageGuard&) = delete;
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

struct CgltfMallocGuard {
    void* ptr = nullptr;

    CgltfMallocGuard() = default;

    ~CgltfMallocGuard() {
        if (ptr != nullptr) {
            std::free(ptr);
        }
    }

    CgltfMallocGuard(const CgltfMallocGuard&) = delete;
    CgltfMallocGuard& operator=(const CgltfMallocGuard&) = delete;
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

std::string DecodeRelativeUri(const char* rawUri, const std::filesystem::path& baseDir) {
    if (rawUri == nullptr || rawUri[0] == '\0' || std::strncmp(rawUri, "data:", 5) == 0) {
        return {};
    }
    std::string decoded(rawUri);
    cgltf_decode_uri(decoded.data());
    decoded.resize(std::strlen(decoded.c_str()));

    const std::filesystem::path resolved =
        baseDir.empty()
            ? std::filesystem::path(decoded).lexically_normal()
            : (baseDir / std::filesystem::path(decoded)).lexically_normal();
    return resolved.generic_string();
}

std::string ResolveTextureViewUri(const cgltf_texture_view& view,
                                  const std::filesystem::path& baseDir) {
    if (view.texture == nullptr ||
        view.texture->image == nullptr ||
        view.texture->image->uri == nullptr) {
        return {};
    }
    return DecodeRelativeUri(view.texture->image->uri, baseDir);
}

void ComputeSmoothTangents(MeshData& mesh) {
    const usize vCount = mesh.vertices.size();
    std::vector<Vec3> tan1(vCount, Vec3{0.0f, 0.0f, 0.0f});
    std::vector<Vec3> tan2(vCount, Vec3{0.0f, 0.0f, 0.0f});

    for (usize t = 0U; t + 2U < mesh.indices.size(); t += 3U) {
        const u32 i0 = mesh.indices[t + 0U];
        const u32 i1 = mesh.indices[t + 1U];
        const u32 i2 = mesh.indices[t + 2U];

        const Vec3& p0  = mesh.vertices[i0].position;
        const Vec3& p1  = mesh.vertices[i1].position;
        const Vec3& p2  = mesh.vertices[i2].position;
        const Vec2& uv0 = mesh.vertices[i0].uv;
        const Vec2& uv1 = mesh.vertices[i1].uv;
        const Vec2& uv2 = mesh.vertices[i2].uv;

        const Vec3 dp1  = p1 - p0;
        const Vec3 dp2  = p2 - p0;
        const Vec2 duv1 = uv1 - uv0;
        const Vec2 duv2 = uv2 - uv0;

        const f32 det = duv1.x * duv2.y - duv2.x * duv1.y;
        if (std::fabs(det) <= 1e-8f) {
            continue;
        }
        const f32  invDet = 1.0f / det;
        const Vec3 sdir   = (dp1 * duv2.y - dp2 * duv1.y) * invDet;
        const Vec3 tdir   = (dp2 * duv1.x - dp1 * duv2.x) * invDet;

        tan1[i0] += sdir;
        tan1[i1] += sdir;
        tan1[i2] += sdir;
        tan2[i0] += tdir;
        tan2[i1] += tdir;
        tan2[i2] += tdir;
    }

    for (usize i = 0U; i < vCount; ++i) {
        const Vec3 n = mesh.vertices[i].normal;
        const Vec3 t = tan1[i] - n * glm::dot(n, tan1[i]);
        const f32  len = glm::length(t);
        if (len > 1e-5f) {
            const Vec3 tn = t / len;
            const f32  w  = (glm::dot(glm::cross(n, tn), tan2[i]) < 0.0f) ? -1.0f : 1.0f;
            mesh.vertices[i].tangent = Vec4{tn.x, tn.y, tn.z, w};
        } else {
            const Vec3 refAxis = (std::fabs(n.y) < 0.999f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
            const Vec3 orthoT  = glm::normalize(glm::cross(refAxis, n));
            mesh.vertices[i].tangent = Vec4{orthoT.x, orthoT.y, orthoT.z, 1.0f};
        }
    }
}

bool ExtractTrianglePrimitive(const cgltf_primitive& prim,
                              const std::string& meshName,
                              const std::filesystem::path& baseDir,
                              MeshData& outMesh,
                              bool generateTangentsIfMissing,
                              std::string* outError) {
    const cgltf_accessor* posAccessor  = nullptr;
    const cgltf_accessor* normAccessor = nullptr;
    const cgltf_accessor* uvAccessor   = nullptr;
    const cgltf_accessor* tanAccessor  = nullptr;

    for (cgltf_size a = 0; a < prim.attributes_count; ++a) {
        const cgltf_attribute& attr = prim.attributes[a];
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
    meshData.name = meshName.empty() ? std::string("gltf_mesh") : meshName;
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
                const Vec3 tv{t[0], t[1], t[2]};
                const f32  len = glm::length(tv);
                const f32  w   = (t[3] < 0.0f) ? -1.0f : 1.0f;
                v.tangent      = (len > kEpsilon) ? Vec4{tv.x / len, tv.y / len, tv.z / len, w}
                                                  : Vec4{1.0f, 0.0f, 0.0f, 1.0f};
            }
        }
    }

    if (prim.indices != nullptr) {
        const cgltf_size indexCount = prim.indices->count;
        if (indexCount == 0 || (indexCount % 3U) != 0U) {
            SetError(outError, "glTF triangle primitive has invalid index count.");
            return false;
        }
        meshData.indices.resize(static_cast<usize>(indexCount));
        for (cgltf_size i = 0; i < indexCount; ++i) {
            const cgltf_size idx = cgltf_accessor_read_index(prim.indices, i);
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

    if (!hasTangents && generateTangentsIfMissing) {
        ComputeSmoothTangents(meshData);
    }

    if (prim.material != nullptr && prim.material->has_pbr_metallic_roughness) {
        meshData.baseColorTexturePath =
            ResolveTextureViewUri(prim.material->pbr_metallic_roughness.base_color_texture, baseDir);
    }

    outMesh = std::move(meshData);
    return true;
}

Transform DecomposeMatrixToTransform(const Mat4& m) noexcept {
    Transform tr{};
    tr.position = Vec3{m[3][0], m[3][1], m[3][2]};

    Vec3 col0{m[0][0], m[0][1], m[0][2]};
    Vec3 col1{m[1][0], m[1][1], m[1][2]};
    Vec3 col2{m[2][0], m[2][1], m[2][2]};

    f32 sx = glm::length(col0);
    f32 sy = glm::length(col1);
    f32 sz = glm::length(col2);

    const Mat3 upper{col0, col1, col2};
    if (glm::determinant(upper) < 0.0f) {
        sx = -sx;
    }

    tr.scale = Vec3{sx, sy, sz};

    Mat3 rotMat(1.0f);
    if (std::fabs(sx) > kEpsilon && std::fabs(sy) > kEpsilon && std::fabs(sz) > kEpsilon) {
        rotMat[0] = col0 / sx;
        rotMat[1] = col1 / sy;
        rotMat[2] = col2 / sz;
        const Quat q   = glm::quat_cast(rotMat);
        const f32  len = glm::length(q);
        tr.rotation    = (len > kEpsilon) ? (q / len) : Quat{1.0f, 0.0f, 0.0f, 0.0f};
    } else {
        tr.rotation = Quat{1.0f, 0.0f, 0.0f, 0.0f};
    }
    return tr;
}

Transform ExtractNodeLocalTransform(const cgltf_node& node) noexcept {
    if (node.has_matrix) {
        Mat4 m(1.0f);
        for (int col = 0; col < 4; ++col) {
            for (int row = 0; row < 4; ++row) {
                m[col][row] = node.matrix[col * 4 + row];
            }
        }
        return DecomposeMatrixToTransform(m);
    }

    Transform tr{};
    if (node.has_translation) {
        tr.position = Vec3{node.translation[0], node.translation[1], node.translation[2]};
    }
    if (node.has_rotation) {
        // glTF stores quaternion as [x, y, z, w]; GLM Quat constructor takes (w, x, y, z)
        const Quat q{node.rotation[3], node.rotation[0], node.rotation[1], node.rotation[2]};
        const f32  len = glm::length(q);
        tr.rotation    = (len > kEpsilon) ? (q / len) : Quat{1.0f, 0.0f, 0.0f, 0.0f};
    }
    if (node.has_scale) {
        tr.scale = Vec3{node.scale[0], node.scale[1], node.scale[2]};
    }
    return tr;
}

bool DecodeDataUriBase64Image(const char* uri, ImageData& outImage) {
    if (uri == nullptr || std::strncmp(uri, "data:", 5) != 0) {
        return false;
    }
    const char* marker = std::strstr(uri, ";base64,");
    if (marker == nullptr) {
        return false;
    }
    const char* b64Start = marker + 8;
    const usize rawLen   = std::strlen(b64Start);
    if (rawLen == 0U) {
        return false;
    }

    // Strip any whitespace and compute exact decoded byte size for cgltf_load_buffer_base64
    std::string clean;
    clean.reserve(rawLen);
    for (usize i = 0U; i < rawLen; ++i) {
        const char ch = b64Start[i];
        if (ch != '\r' && ch != '\n' && ch != ' ' && ch != '\t') {
            clean.push_back(ch);
        }
    }
    if (clean.size() < 4U || (clean.size() % 4U) != 0U) {
        return false;
    }
    usize padding = 0U;
    if (clean.back() == '=') {
        ++padding;
        if (clean.size() >= 2U && clean[clean.size() - 2U] == '=') {
            ++padding;
        }
    }
    const usize decodedSize = (clean.size() / 4U) * 3U - padding;
    if (decodedSize == 0U) {
        return false;
    }

    cgltf_options    opts{};
    CgltfMallocGuard decoded{};
    if (cgltf_load_buffer_base64(&opts, decodedSize, clean.c_str(), &decoded.ptr) != cgltf_result_success ||
        decoded.ptr == nullptr) {
        return false;
    }

    return LoadImageFromMemory(
        std::span<const u8>(static_cast<const u8*>(decoded.ptr), decodedSize),
        outImage,
        nullptr);
}

i32 ResolveImageIndex(const cgltf_data* data, const cgltf_texture_view& view) noexcept {
    if (data == nullptr || data->images == nullptr || data->images_count == 0 ||
        view.texture == nullptr || view.texture->image == nullptr) {
        return -1;
    }
    const cgltf_image* img = view.texture->image;
    if (img < data->images || img >= (data->images + data->images_count)) {
        return -1;
    }
    return static_cast<i32>(img - data->images);
}

bool ExtractGltfScene(const cgltf_data* data,
                      const std::filesystem::path& baseDir,
                      GltfSceneData& outScene,
                      std::string* outError) {
    if (data == nullptr) {
        SetError(outError, "glTF data pointer is null.");
        return false;
    }

    GltfSceneData scene{};
    if (data->scene != nullptr && data->scene->name != nullptr && data->scene->name[0] != '\0') {
        scene.name = data->scene->name;
    } else {
        scene.name = "gltf_scene";
    }

    // 1. Deduplicated images (buffer_view / data: base64 / external URI)
    scene.textures.resize(static_cast<usize>(data->images_count));
    for (cgltf_size i = 0; i < data->images_count; ++i) {
        const cgltf_image& srcImg = data->images[i];
        GltfTextureAsset&  dstTex = scene.textures[static_cast<usize>(i)];
        dstTex.name = (srcImg.name != nullptr && srcImg.name[0] != '\0')
                          ? std::string(srcImg.name)
                          : ("gltf_image_" + std::to_string(i));

        if (srcImg.buffer_view != nullptr) {
            const u8* bvData = cgltf_buffer_view_data(srcImg.buffer_view);
            if (bvData != nullptr && srcImg.buffer_view->size > 0U) {
                ImageData decoded{};
                if (LoadImageFromMemory(std::span<const u8>(bvData, static_cast<usize>(srcImg.buffer_view->size)),
                                        decoded,
                                        nullptr)) {
                    dstTex.embeddedImage = std::move(decoded);
                    dstTex.isEmbedded    = true;
                }
            }
        } else if (srcImg.uri != nullptr && srcImg.uri[0] != '\0') {
            if (std::strncmp(srcImg.uri, "data:", 5) == 0) {
                ImageData decoded{};
                if (DecodeDataUriBase64Image(srcImg.uri, decoded)) {
                    dstTex.embeddedImage = std::move(decoded);
                    dstTex.isEmbedded    = true;
                }
            } else {
                dstTex.uriPath    = DecodeRelativeUri(srcImg.uri, baseDir);
                dstTex.isEmbedded = false;
            }
        }
    }

    // 2. Materials
    scene.materials.resize(static_cast<usize>(data->materials_count));
    for (cgltf_size i = 0; i < data->materials_count; ++i) {
        const cgltf_material& srcMat = data->materials[i];
        GltfMaterialAsset&    dstMat = scene.materials[static_cast<usize>(i)];

        if (srcMat.name != nullptr && srcMat.name[0] != '\0') {
            dstMat.material.name = srcMat.name;
        } else {
            dstMat.material.name = "gltf_material_" + std::to_string(i);
        }

        dstMat.material.doubleSided = (srcMat.double_sided != 0);
        switch (srcMat.alpha_mode) {
            case cgltf_alpha_mode_mask:  dstMat.material.alphaMode = MaterialAlphaMode::Mask; break;
            case cgltf_alpha_mode_blend: dstMat.material.alphaMode = MaterialAlphaMode::Blend; break;
            case cgltf_alpha_mode_opaque:
            default:                     dstMat.material.alphaMode = MaterialAlphaMode::Opaque; break;
        }
        dstMat.material.alphaCutoff    = srcMat.alpha_cutoff;
        dstMat.material.emissiveFactor = Vec3{
            srcMat.emissive_factor[0], srcMat.emissive_factor[1], srcMat.emissive_factor[2]
        };

        if (srcMat.has_pbr_metallic_roughness) {
            const auto& pbr = srcMat.pbr_metallic_roughness;
            dstMat.material.baseColorFactor = Vec4{
                pbr.base_color_factor[0],
                pbr.base_color_factor[1],
                pbr.base_color_factor[2],
                pbr.base_color_factor[3]
            };
            dstMat.material.metallicFactor               = pbr.metallic_factor;
            dstMat.material.roughnessFactor              = pbr.roughness_factor;
            dstMat.material.baseColorTexturePath         = ResolveTextureViewUri(pbr.base_color_texture, baseDir);
            dstMat.material.metallicRoughnessTexturePath = ResolveTextureViewUri(pbr.metallic_roughness_texture, baseDir);
            dstMat.baseColorTextureIndex                 = ResolveImageIndex(data, pbr.base_color_texture);
            dstMat.metallicRoughnessTextureIndex         = ResolveImageIndex(data, pbr.metallic_roughness_texture);
        }

        dstMat.material.normalTexturePath   = ResolveTextureViewUri(srcMat.normal_texture, baseDir);
        dstMat.material.emissiveTexturePath = ResolveTextureViewUri(srcMat.emissive_texture, baseDir);
        dstMat.normalTextureIndex           = ResolveImageIndex(data, srcMat.normal_texture);
        dstMat.emissiveTextureIndex         = ResolveImageIndex(data, srcMat.emissive_texture);

        if (srcMat.occlusion_texture.texture != nullptr) {
            dstMat.material.occlusionStrength    = srcMat.occlusion_texture.scale;
            dstMat.material.occlusionTexturePath = ResolveTextureViewUri(srcMat.occlusion_texture, baseDir);
            dstMat.occlusionTextureIndex         = ResolveImageIndex(data, srcMat.occlusion_texture);
        }

        dstMat.material.Sanitize();
    }

    // 3. All triangle primitives across all meshes (auto-generating normals and smooth tangents)
    std::unordered_map<const cgltf_mesh*, std::vector<u32>> meshToPrimitives;
    meshToPrimitives.reserve(static_cast<usize>(data->meshes_count));

    for (cgltf_size m = 0; m < data->meshes_count; ++m) {
        const cgltf_mesh& srcMesh = data->meshes[m];
        const std::string baseName =
            (srcMesh.name != nullptr && srcMesh.name[0] != '\0')
                ? std::string(srcMesh.name)
                : ("gltf_mesh_" + std::to_string(m));

        std::vector<u32> primList;
        for (cgltf_size p = 0; p < srcMesh.primitives_count; ++p) {
            const cgltf_primitive& srcPrim = srcMesh.primitives[p];
            if (srcPrim.type != cgltf_primitive_type_triangles) {
                continue;
            }

            const std::string primName =
                (srcMesh.primitives_count > 1U) ? (baseName + "_p" + std::to_string(p)) : baseName;

            MeshData primMesh{};
            if (!ExtractTrianglePrimitive(srcPrim, primName, baseDir, primMesh, true, outError)) {
                return false;
            }

            i32 matIndex = -1;
            if (srcPrim.material != nullptr && data->materials != nullptr &&
                srcPrim.material >= data->materials &&
                srcPrim.material < (data->materials + data->materials_count)) {
                matIndex = static_cast<i32>(srcPrim.material - data->materials);
            }

            const u32 primId = static_cast<u32>(scene.primitives.size());
            scene.primitives.push_back(GltfPrimitiveAsset{std::move(primMesh), matIndex});
            primList.push_back(primId);
        }

        if (!primList.empty()) {
            meshToPrimitives.emplace(&srcMesh, std::move(primList));
        }
    }

    if (scene.primitives.empty()) {
        SetError(outError, "glTF scene contains no triangle primitives.");
        return false;
    }

    // 4. Node hierarchy traversal + world bounds calculation
    std::vector<Mat4> nodeWorldMatrices;
    const auto visitNode = [&](auto&& self, const cgltf_node* node, i32 parentIdx, const Mat4& parentWorld) -> void {
        if (node == nullptr) {
            return;
        }
        GltfNodeAsset nodeAsset{};
        nodeAsset.name = (node->name != nullptr && node->name[0] != '\0')
                             ? std::string(node->name)
                             : ("gltf_node_" + std::to_string(scene.nodes.size()));
        nodeAsset.localTransform = ExtractNodeLocalTransform(*node);
        nodeAsset.parentIndex    = parentIdx;

        if (node->mesh != nullptr) {
            const auto it = meshToPrimitives.find(node->mesh);
            if (it != meshToPrimitives.end()) {
                nodeAsset.primitiveIndices = it->second;
            }
        }

        const Mat4 worldMat = parentWorld * nodeAsset.localTransform.ToMatrix();
        for (const u32 primIdx : nodeAsset.primitiveIndices) {
            const AABB& localB = scene.primitives[primIdx].mesh.localBounds;
            if (localB.IsValid()) {
                scene.sceneBounds.Expand(localB.TransformBy(worldMat));
            }
        }

        const i32 myIdx = static_cast<i32>(scene.nodes.size());
        scene.nodes.push_back(std::move(nodeAsset));
        nodeWorldMatrices.push_back(worldMat);

        for (cgltf_size c = 0; c < node->children_count; ++c) {
            self(self, node->children[c], myIdx, worldMat);
        }
    };

    if (data->scene != nullptr && data->scene->nodes_count > 0) {
        for (cgltf_size i = 0; i < data->scene->nodes_count; ++i) {
            visitNode(visitNode, data->scene->nodes[i], -1, Mat4(1.0f));
        }
    } else if (data->nodes_count > 0) {
        for (cgltf_size i = 0; i < data->nodes_count; ++i) {
            if (data->nodes[i].parent == nullptr) {
                visitNode(visitNode, &data->nodes[i], -1, Mat4(1.0f));
            }
        }
    } else {
        // Fallback synthetic root node attaching all primitives when glTF omits a nodes array
        GltfNodeAsset root{};
        root.name        = "gltf_root";
        root.parentIndex = -1;
        root.primitiveIndices.reserve(scene.primitives.size());
        for (u32 i = 0U; i < static_cast<u32>(scene.primitives.size()); ++i) {
            root.primitiveIndices.push_back(i);
            if (scene.primitives[i].mesh.localBounds.IsValid()) {
                scene.sceneBounds.Expand(scene.primitives[i].mesh.localBounds);
            }
        }
        scene.nodes.push_back(std::move(root));
    }

    if (!scene.IsValid()) {
        SetError(outError, "glTF scene produced no valid nodes or primitives.");
        return false;
    }

    outScene = std::move(scene);
    return true;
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
            if (mat->occlusion_texture.texture != nullptr) {
                matData.occlusionStrength    = mat->occlusion_texture.scale;
                matData.occlusionTexturePath = ResolveTextureViewUri(mat->occlusion_texture, baseDir);
            }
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

MeshData CreateUvSphereMesh(u32 stacks, u32 slices, f32 radius) noexcept {
    if (stacks < 3U || slices < 3U || !std::isfinite(radius) || radius <= 0.0f) {
        return MeshData{};
    }

    MeshData mesh{};
    try {
        mesh.name = "UvSphere";
        const u32 stride = slices + 1U;
        mesh.vertices.reserve(static_cast<usize>(stacks + 1U) * static_cast<usize>(stride));
        mesh.indices.reserve(static_cast<usize>(stacks) * static_cast<usize>(slices) * 6U);

        for (u32 i = 0U; i <= stacks; ++i) {
            const f32 vCoord = static_cast<f32>(i) / static_cast<f32>(stacks);
            const f32 phi    = kPi * vCoord;
            const f32 sinPhi = std::sin(phi);
            const f32 cosPhi = std::cos(phi);

            for (u32 j = 0U; j <= slices; ++j) {
                const f32 uCoord   = static_cast<f32>(j) / static_cast<f32>(slices);
                const f32 theta    = 2.0f * kPi * uCoord;
                const f32 cosTheta = std::cos(theta);
                const f32 sinTheta = std::sin(theta);

                const Vec3 normal{sinPhi * cosTheta, cosPhi, sinPhi * sinTheta};
                const Vec3 pos     = normal * radius;
                const Vec4 tangent{-sinTheta, 0.0f, cosTheta, 1.0f};

                mesh.vertices.push_back(Vertex3D{pos, normal, Vec2{uCoord, vCoord}, tangent});
                mesh.localBounds.Expand(pos);
            }
        }

        for (u32 i = 0U; i < stacks; ++i) {
            for (u32 j = 0U; j < slices; ++j) {
                const u32 a = i * stride + j;
                const u32 b = (i + 1U) * stride + j;
                const u32 c = (i + 1U) * stride + (j + 1U);
                const u32 d = i * stride + (j + 1U);

                if (i == 0U) {
                    // North pole cap: single non-degenerate outward CCW triangle
                    mesh.indices.push_back(a);
                    mesh.indices.push_back(c);
                    mesh.indices.push_back(b);
                } else if (i + 1U == stacks) {
                    // South pole cap: single non-degenerate outward CCW triangle
                    mesh.indices.push_back(a);
                    mesh.indices.push_back(d);
                    mesh.indices.push_back(b);
                } else {
                    mesh.indices.push_back(a);
                    mesh.indices.push_back(d);
                    mesh.indices.push_back(b);

                    mesh.indices.push_back(d);
                    mesh.indices.push_back(c);
                    mesh.indices.push_back(b);
                }
            }
        }
    } catch (...) {
        return MeshData{};
    }
    return mesh;
}

MeshData CreatePlaneMesh(f32 width, f32 depth, f32 uvScale) noexcept {
    if (!std::isfinite(width) || !std::isfinite(depth) || !std::isfinite(uvScale) ||
        width <= 0.0f || depth <= 0.0f || uvScale <= 0.0f) {
        return MeshData{};
    }

    MeshData mesh{};
    try {
        mesh.name = "Plane";
        const f32  hw = width * 0.5f;
        const f32  hd = depth * 0.5f;
        const Vec3 n{0.0f, 1.0f, 0.0f};
        const Vec4 t{1.0f, 0.0f, 0.0f, 1.0f};

        mesh.vertices = {
            Vertex3D{Vec3{-hw, 0.0f,  hd}, n, Vec2{0.0f,    uvScale}, t},
            Vertex3D{Vec3{ hw, 0.0f,  hd}, n, Vec2{uvScale, uvScale}, t},
            Vertex3D{Vec3{ hw, 0.0f, -hd}, n, Vec2{uvScale, 0.0f},    t},
            Vertex3D{Vec3{-hw, 0.0f, -hd}, n, Vec2{0.0f,    0.0f},    t}
        };
        mesh.indices = {0U, 1U, 2U, 0U, 2U, 3U};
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

bool LoadHdrImageFromMemory(std::span<const u8> encodedBytes,
                            HdrImageData& outImage,
                            std::string* outError) noexcept {
    outImage = HdrImageData{};
    ClearError(outError);

    try {
        if (encodedBytes.empty()) {
            SetError(outError, "HDR image memory buffer is empty.");
            return false;
        }
        if (encodedBytes.size() > static_cast<usize>(std::numeric_limits<int>::max())) {
            SetError(outError, "HDR image memory buffer exceeds stb_image size limit.");
            return false;
        }

        // Keep (0, 0) at top-left (zenith at top row, matching Vulkan & Radiance .hdr)
        stbi_set_flip_vertically_on_load(0);

        int width       = 0;
        int height      = 0;
        int srcChannels = 0;

        StbiFloatImageGuard guard{
            stbi_loadf_from_memory(encodedBytes.data(),
                                   static_cast<int>(encodedBytes.size()),
                                   &width,
                                   &height,
                                   &srcChannels,
                                   STBI_rgb_alpha)
        };
        if (guard.ptr == nullptr || width <= 0 || height <= 0) {
            const char* reason = stbi_failure_reason();
            SetError(outError, (reason != nullptr) ? reason : "Failed to decode HDR image from memory.");
            return false;
        }

        const u64 pixelCount = static_cast<u64>(width) * static_cast<u64>(height);
        if (pixelCount > (static_cast<u64>(std::numeric_limits<usize>::max()) / 4ULL)) {
            SetError(outError, "Decoded HDR image float count overflow.");
            return false;
        }
        const usize floatCount = static_cast<usize>(pixelCount) * 4ULL;

        outImage.width    = static_cast<u32>(width);
        outImage.height   = static_cast<u32>(height);
        outImage.channels = 4U;
        outImage.pixels.resize(floatCount);

        for (usize i = 0U; i < floatCount; i += 4U) {
            const f32 r = guard.ptr[i + 0U];
            const f32 g = guard.ptr[i + 1U];
            const f32 b = guard.ptr[i + 2U];
            outImage.pixels[i + 0U] = (std::isfinite(r) && r > 0.0f) ? r : 0.0f;
            outImage.pixels[i + 1U] = (std::isfinite(g) && g > 0.0f) ? g : 0.0f;
            outImage.pixels[i + 2U] = (std::isfinite(b) && b > 0.0f) ? b : 0.0f;
            outImage.pixels[i + 3U] = 1.0f;
        }
        return true;
    } catch (...) {
        outImage = HdrImageData{};
        SetError(outError, "Unexpected exception while decoding HDR image from memory.");
        return false;
    }
}

bool LoadHdrImageFromFile(const std::filesystem::path& path,
                          HdrImageData& outImage,
                          std::string* outError) noexcept {
    outImage = HdrImageData{};
    ClearError(outError);

    try {
        std::error_code ec{};
        if (path.empty() || !std::filesystem::is_regular_file(path, ec) || ec) {
            SetError(outError, "HDR image file does not exist or is not a regular file.");
            return false;
        }

        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file.is_open()) {
            SetError(outError, "Failed to open HDR image file for reading.");
            return false;
        }

        const std::streamsize fileSize = file.tellg();
        if (fileSize <= 0) {
            SetError(outError, "HDR image file is empty.");
            return false;
        }

        std::vector<u8> bytes(static_cast<usize>(fileSize));
        file.seekg(0, std::ios::beg);
        if (!file.read(reinterpret_cast<char*>(bytes.data()), fileSize)) {
            SetError(outError, "Failed to read HDR image file contents.");
            return false;
        }

        return LoadHdrImageFromMemory(bytes, outImage, outError);
    } catch (...) {
        outImage = HdrImageData{};
        SetError(outError, "Unexpected exception while loading HDR image from file.");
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

bool LoadGltfSceneFromMemory(std::span<const u8> gltfBytes,
                             const std::filesystem::path& baseDir,
                             GltfSceneData& outScene,
                             std::string* outError) noexcept {
    outScene = GltfSceneData{};
    ClearError(outError);

    try {
        if (gltfBytes.empty()) {
            SetError(outError, "glTF scene memory buffer is empty.");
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

        return ExtractGltfScene(guard.ptr, baseDir, outScene, outError);
    } catch (...) {
        outScene = GltfSceneData{};
        SetError(outError, "Unexpected exception while loading glTF scene from memory.");
        return false;
    }
}

bool LoadGltfSceneFromFile(const std::filesystem::path& path,
                           GltfSceneData& outScene,
                           std::string* outError) noexcept {
    outScene = GltfSceneData{};
    ClearError(outError);

    try {
        std::error_code ec{};
        if (path.empty() || !std::filesystem::is_regular_file(path, ec) || ec) {
            SetError(outError, "glTF scene file does not exist or is not a regular file.");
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

        return ExtractGltfScene(guard.ptr, path.parent_path(), outScene, outError);
    } catch (...) {
        outScene = GltfSceneData{};
        SetError(outError, "Unexpected exception while loading glTF scene from file.");
        return false;
    }
}

bool PopulateSceneFromGltf(const GltfSceneData& gltfScene,
                           Scene& outScene,
                           std::vector<Entity>* outCreatedEntities) noexcept {
    if (outCreatedEntities != nullptr) {
        outCreatedEntities->clear();
    }
    if (!gltfScene.IsValid()) {
        return false;
    }

    try {
        auto&               registry = outScene.GetRegistry();
        std::vector<Entity> nodeEntities(gltfScene.nodes.size(), kNullEntity);

        for (usize i = 0U; i < gltfScene.nodes.size(); ++i) {
            const GltfNodeAsset& node = gltfScene.nodes[i];
            const char*          name = node.name.empty() ? "GltfNode" : node.name.c_str();
            const Entity         ent  = outScene.CreateEntity(name);
            nodeEntities[i]           = ent;

            auto& tf = registry.get<TransformComponent>(ent);
            tf.local = node.localTransform;
            outScene.MarkTransformDirty(ent);

            if (outCreatedEntities != nullptr) {
                outCreatedEntities->push_back(ent);
            }
        }

        for (usize i = 0U; i < gltfScene.nodes.size(); ++i) {
            const i32 parentIdx = gltfScene.nodes[i].parentIndex;
            if (parentIdx >= 0 && static_cast<usize>(parentIdx) < nodeEntities.size()) {
                (void)outScene.SetParent(nodeEntities[i], nodeEntities[static_cast<usize>(parentIdx)]);
            }
        }

        for (usize i = 0U; i < gltfScene.nodes.size(); ++i) {
            const GltfNodeAsset& node   = gltfScene.nodes[i];
            const Entity         parent = nodeEntities[i];

            for (usize p = 0U; p < node.primitiveIndices.size(); ++p) {
                const u32 primIdx = node.primitiveIndices[p];
                if (primIdx >= gltfScene.primitives.size()) {
                    continue;
                }
                const GltfPrimitiveAsset& prim = gltfScene.primitives[primIdx];
                const u32 meshAssetId          = primIdx + 1U;
                const u32 materialAssetId      = (prim.materialIndex >= 0)
                                                     ? (static_cast<u32>(prim.materialIndex) + 1U)
                                                     : 0U;

                Entity targetEnt = parent;
                if (p > 0U) {
                    const std::string subName = node.name + "_prim" + std::to_string(p);
                    targetEnt                 = outScene.CreateEntity(subName.c_str());
                    (void)outScene.SetParent(targetEnt, parent);
                    if (outCreatedEntities != nullptr) {
                        outCreatedEntities->push_back(targetEnt);
                    }
                }

                registry.emplace<MeshComponent>(
                    targetEnt,
                    MeshComponent{meshAssetId, materialAssetId, prim.mesh.localBounds, true});
            }
        }

        outScene.UpdateWorldTransforms();
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace ixion
