#include "ixion/engine/MeshOptimizer.h"

#if defined(_MSC_VER)
    #pragma warning(push, 0)
#elif defined(__GNUC__) || defined(__clang__)
    #pragma GCC diagnostic push
    #pragma GCC diagnostic ignored "-Wall"
    #pragma GCC diagnostic ignored "-Wextra"
    #pragma GCC diagnostic ignored "-Wpedantic"
#endif

#include <meshoptimizer.h>

#if defined(_MSC_VER)
    #pragma warning(pop)
#elif defined(__GNUC__) || defined(__clang__)
    #pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

namespace ixion {
namespace {

constexpr f32 kOverdrawThreshold = 1.05f;
constexpr f32 kMinCameraDistance = 1e-4f;

void SetError(std::string* outError, const char* message) noexcept {
    if (outError != nullptr) {
        try {
            *outError = (message != nullptr) ? message : "Unknown mesh optimizer error.";
        } catch (...) {
        }
    }
}

void ClearError(std::string* outError) noexcept {
    if (outError != nullptr) {
        outError->clear();
    }
}

bool IsFiniteVec3(const Vec3& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool IsFiniteVec4(const Vec4& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w);
}

bool FitsInU32(usize value) noexcept {
    return value <= static_cast<usize>(std::numeric_limits<u32>::max());
}

MeshOptimizeOptions SanitizeOptions(const MeshOptimizeOptions& raw) noexcept {
    MeshOptimizeOptions opts = raw;
    opts.maxVerticesPerMeshlet  = std::clamp(opts.maxVerticesPerMeshlet, 3U, kMaxMeshletVertices);
    opts.maxTrianglesPerMeshlet = std::clamp(opts.maxTrianglesPerMeshlet, 1U, kMaxMeshletTriangles);
    opts.maxLodCount            = std::clamp(opts.maxLodCount, 1U, kMaxMeshLodLevels);
    opts.coneWeight             = std::isfinite(opts.coneWeight)
                                      ? std::clamp(opts.coneWeight, 0.0f, 1.0f)
                                      : 0.25f;
    opts.maxSimplificationError = std::isfinite(opts.maxSimplificationError)
                                      ? std::max(opts.maxSimplificationError, 0.0f)
                                      : 0.05f;

    constexpr std::array<f32, kMaxMeshLodLevels> kDefaultRatios{1.0f, 0.5f, 0.25f, 0.125f};
    for (usize i = 0U; i < kMaxMeshLodLevels; ++i) {
        if (!std::isfinite(opts.lodRatios[i])) {
            opts.lodRatios[i] = kDefaultRatios[i];
        } else {
            opts.lodRatios[i] = std::clamp(opts.lodRatios[i], 0.0f, 1.0f);
        }
    }
    return opts;
}

} // namespace

bool BuildOptimizedMesh(const MeshData& source,
                        OptimizedMeshData& outMesh,
                        const MeshOptimizeOptions& options,
                        std::string* outError) noexcept {
    outMesh = OptimizedMeshData{};
    ClearError(outError);

    try {
        if (source.vertices.empty()) {
            SetError(outError, "Source mesh has no vertices.");
            return false;
        }
        if (source.indices.empty()) {
            SetError(outError, "Source mesh has no indices.");
            return false;
        }
        if ((source.indices.size() % 3U) != 0U) {
            SetError(outError, "Source mesh index count is not a multiple of 3.");
            return false;
        }
        if (!FitsInU32(source.vertices.size()) || !FitsInU32(source.indices.size())) {
            SetError(outError, "Source mesh vertex or index count exceeds u32 range.");
            return false;
        }

        const usize srcVertexCount = source.vertices.size();
        for (usize i = 0U; i < srcVertexCount; ++i) {
            if (!IsFiniteVec3(source.vertices[i].position)) {
                SetError(outError, "Source mesh contains a vertex with non-finite position.");
                return false;
            }
        }
        for (const u32 idx : source.indices) {
            if (static_cast<usize>(idx) >= srcVertexCount) {
                SetError(outError, "Source mesh contains an index out of vertex bounds.");
                return false;
            }
        }

        const MeshOptimizeOptions opts = SanitizeOptions(options);

        // 1. Remap duplicate vertices over full Vertex3D (48 B) preserving UV seams & hard normals
        std::vector<u32> remap(srcVertexCount, 0U);
        const usize      uniqueVertexCount = meshopt_generateVertexRemap(
            remap.data(),
            source.indices.data(),
            source.indices.size(),
            source.vertices.data(),
            srcVertexCount,
            sizeof(Vertex3D));

        if (uniqueVertexCount == 0U || !FitsInU32(uniqueVertexCount)) {
            SetError(outError, "Failed to generate valid vertex remap.");
            return false;
        }

        std::vector<Vertex3D> vertices(uniqueVertexCount);
        std::vector<u32>      lod0Indices(source.indices.size(), 0U);
        meshopt_remapVertexBuffer(vertices.data(),
                                  source.vertices.data(),
                                  srcVertexCount,
                                  sizeof(Vertex3D),
                                  remap.data());
        meshopt_remapIndexBuffer(lod0Indices.data(),
                                 source.indices.data(),
                                 source.indices.size(),
                                 remap.data());

        // 2. Optimize LOD0 index & vertex buffers (cache -> overdraw -> fetch)
        if (opts.optimizeVertexCache) {
            std::vector<u32> optimized(lod0Indices.size(), 0U);
            meshopt_optimizeVertexCache(optimized.data(),
                                        lod0Indices.data(),
                                        lod0Indices.size(),
                                        vertices.size());
            lod0Indices = std::move(optimized);
        }

        if (opts.optimizeOverdraw) {
            std::vector<u32> optimized(lod0Indices.size(), 0U);
            meshopt_optimizeOverdraw(optimized.data(),
                                     lod0Indices.data(),
                                     lod0Indices.size(),
                                     &vertices[0].position.x,
                                     vertices.size(),
                                     sizeof(Vertex3D),
                                     kOverdrawThreshold);
            lod0Indices = std::move(optimized);
        }

        if (opts.optimizeVertexFetch) {
            std::vector<Vertex3D> fetched(vertices.size());
            const usize           fetchedCount = meshopt_optimizeVertexFetch(
                fetched.data(),
                lod0Indices.data(),
                lod0Indices.size(),
                vertices.data(),
                vertices.size(),
                sizeof(Vertex3D));
            if (fetchedCount == 0U) {
                SetError(outError, "Vertex fetch optimization produced zero vertices.");
                return false;
            }
            fetched.resize(fetchedCount);
            vertices = std::move(fetched);
        }

        // 3. Recompute local AABB and bounding sphere from compacted vertices
        AABB localBounds{};
        for (const Vertex3D& v : vertices) {
            localBounds.Expand(v.position);
        }
        if (!localBounds.IsValid()) {
            SetError(outError, "Failed to compute valid local AABB for optimized mesh.");
            return false;
        }

        const Vec3 sphereCenter = localBounds.Center();
        f32        maxRadiusSq  = 0.0f;
        for (const Vertex3D& v : vertices) {
            const Vec3 delta = v.position - sphereCenter;
            const f32  dSq   = delta.x * delta.x + delta.y * delta.y + delta.z * delta.z;
            if (dSq > maxRadiusSq) {
                maxRadiusSq = dSq;
            }
        }
        const f32 sphereRadius = std::sqrt(maxRadiusSq);

        // 4. Build discrete LOD chain (LOD0 .. maxLodCount - 1)
        std::vector<std::vector<u32>> perLodIndices;
        std::vector<f32>              perLodErrors;
        perLodIndices.reserve(opts.maxLodCount);
        perLodErrors.reserve(opts.maxLodCount);

        perLodIndices.push_back(std::move(lod0Indices));
        perLodErrors.push_back(0.0f);

        const f32 simplifyScale = meshopt_simplifyScale(&vertices[0].position.x,
                                                        vertices.size(),
                                                        sizeof(Vertex3D));
        const usize        lod0TriangleCount = perLodIndices[0].size() / 3U;
        const unsigned int simplifyFlags     = opts.lockBorders
                                                   ? static_cast<unsigned int>(meshopt_SimplifyLockBorder)
                                                   : 0U;

        for (u32 lod = 1U; lod < opts.maxLodCount; ++lod) {
            const usize prevTriangleCount = perLodIndices.back().size() / 3U;
            if (prevTriangleCount <= static_cast<usize>(opts.minTrianglesForNextLod)) {
                break;
            }

            const f32 ratio = opts.lodRatios[lod];
            if (ratio <= 0.0f) {
                break;
            }

            usize targetTriangleCount = static_cast<usize>(
                std::floor(static_cast<f64>(lod0TriangleCount) * static_cast<f64>(ratio) + 0.5));
            targetTriangleCount = std::max<usize>(targetTriangleCount, 1U);
            if (targetTriangleCount >= prevTriangleCount) {
                targetTriangleCount = prevTriangleCount - 1U;
            }
            if (targetTriangleCount == 0U) {
                break;
            }

            const usize      targetIndexCount = targetTriangleCount * 3U;
            std::vector<u32> simplified(perLodIndices[0].size(), 0U);
            f32              resultError = 0.0f;

            const usize simplifiedCount = meshopt_simplify(
                simplified.data(),
                perLodIndices[0].data(),
                perLodIndices[0].size(),
                &vertices[0].position.x,
                vertices.size(),
                sizeof(Vertex3D),
                targetIndexCount,
                opts.maxSimplificationError,
                simplifyFlags,
                &resultError);

            if (simplifiedCount < 3U || (simplifiedCount % 3U) != 0U) {
                break;
            }

            const usize simplifiedTriangleCount = simplifiedCount / 3U;
            // Require at least a 10% triangle reduction vs previous LOD to avoid redundant levels
            if (simplifiedTriangleCount >= prevTriangleCount ||
                simplifiedTriangleCount * 10ULL > prevTriangleCount * 9ULL) {
                break;
            }

            simplified.resize(simplifiedCount);
            if (opts.optimizeVertexCache) {
                std::vector<u32> cached(simplified.size(), 0U);
                meshopt_optimizeVertexCache(cached.data(),
                                            simplified.data(),
                                            simplified.size(),
                                            vertices.size());
                simplified = std::move(cached);
            }

            f32 localError = 0.0f;
            if (std::isfinite(resultError) && resultError > 0.0f &&
                std::isfinite(simplifyScale) && simplifyScale > 0.0f) {
                localError = resultError * simplifyScale;
            }
            localError = std::max(localError, perLodErrors.back());

            perLodIndices.push_back(std::move(simplified));
            perLodErrors.push_back(localError);
        }

        // 5. Partition every LOD into bounded meshlets with 4-byte aligned triangle offsets
        OptimizedMeshData result{};
        result.vertices       = std::move(vertices);
        result.localBounds    = localBounds;
        result.boundingSphere = Vec4{sphereCenter.x, sphereCenter.y, sphereCenter.z, sphereRadius};
        result.name           = source.name;
        result.lods.reserve(perLodIndices.size());

        usize totalIndexCount = 0U;
        for (const auto& idxVec : perLodIndices) {
            totalIndexCount += idxVec.size();
        }
        if (!FitsInU32(totalIndexCount)) {
            SetError(outError, "Combined LOD index count exceeds u32 range.");
            return false;
        }
        result.lodIndices.reserve(totalIndexCount);

        for (usize lodIdx = 0U; lodIdx < perLodIndices.size(); ++lodIdx) {
            const std::vector<u32>& lodIdxBuf = perLodIndices[lodIdx];

            if (!FitsInU32(result.lodIndices.size()) || !FitsInU32(result.meshlets.size())) {
                SetError(outError, "LOD or meshlet buffer offset exceeds u32 range.");
                return false;
            }

            const u32 indexOffset   = static_cast<u32>(result.lodIndices.size());
            const u32 indexCount    = static_cast<u32>(lodIdxBuf.size());
            const u32 meshletOffset = static_cast<u32>(result.meshlets.size());

            result.lodIndices.insert(result.lodIndices.end(), lodIdxBuf.begin(), lodIdxBuf.end());

            const usize maxMeshlets = meshopt_buildMeshletsBound(
                lodIdxBuf.size(),
                opts.maxVerticesPerMeshlet,
                opts.maxTrianglesPerMeshlet);

            if (maxMeshlets == 0U) {
                SetError(outError, "meshopt_buildMeshletsBound returned zero.");
                return false;
            }

            std::vector<meshopt_Meshlet> tmpMeshlets(maxMeshlets);
            std::vector<u32>             tmpMeshletVertices(lodIdxBuf.size(), 0U);
            std::vector<u8>              tmpMeshletTriangles(lodIdxBuf.size(), 0U);

            const usize meshletCount = meshopt_buildMeshlets(
                tmpMeshlets.data(),
                tmpMeshletVertices.data(),
                tmpMeshletTriangles.data(),
                lodIdxBuf.data(),
                lodIdxBuf.size(),
                &result.vertices[0].position.x,
                result.vertices.size(),
                sizeof(Vertex3D),
                opts.maxVerticesPerMeshlet,
                opts.maxTrianglesPerMeshlet,
                opts.coneWeight);

            if (meshletCount == 0U || !FitsInU32(meshletCount)) {
                SetError(outError, "meshopt_buildMeshlets produced an invalid meshlet count.");
                return false;
            }

            result.meshlets.reserve(result.meshlets.size() + meshletCount);

            for (usize m = 0U; m < meshletCount; ++m) {
                const meshopt_Meshlet& srcM = tmpMeshlets[m];
                const usize            vOff = static_cast<usize>(srcM.vertex_offset);
                const usize            tOff = static_cast<usize>(srcM.triangle_offset);
                const usize            vCnt = static_cast<usize>(srcM.vertex_count);
                const usize            tCnt = static_cast<usize>(srcM.triangle_count);

                if (vCnt == 0U || tCnt == 0U ||
                    vOff + vCnt > tmpMeshletVertices.size() ||
                    tOff + tCnt * 3U > tmpMeshletTriangles.size()) {
                    SetError(outError, "Internal meshlet slice out of temporary buffer bounds.");
                    return false;
                }

                // Optimize local vertex/triangle ordering inside each meshlet
                meshopt_optimizeMeshlet(
                    tmpMeshletVertices.data() + vOff,
                    tmpMeshletTriangles.data() + tOff,
                    tCnt,
                    vCnt);

                const meshopt_Bounds bounds = meshopt_computeMeshletBounds(
                    tmpMeshletVertices.data() + vOff,
                    tmpMeshletTriangles.data() + tOff,
                    tCnt,
                    &result.vertices[0].position.x,
                    result.vertices.size(),
                    sizeof(Vertex3D));

                if (!FitsInU32(result.meshletVertices.size()) ||
                    !FitsInU32(result.meshletTriangles.size())) {
                    SetError(outError, "Meshlet vertex or triangle buffer offset exceeds u32 range.");
                    return false;
                }

                MeshletDescriptor desc{};
                desc.vertexOffset   = static_cast<u32>(result.meshletVertices.size());
                desc.triangleOffset = static_cast<u32>(result.meshletTriangles.size());
                desc.vertexCount    = static_cast<u32>(vCnt);
                desc.triangleCount  = static_cast<u32>(tCnt);

                const f32 safeRadius = (std::isfinite(bounds.radius) && bounds.radius >= 0.0f)
                                           ? bounds.radius
                                           : 0.0f;
                const f32 safeCutoff = std::isfinite(bounds.cone_cutoff) ? bounds.cone_cutoff : 1.0f;

                desc.boundingSphere    = Vec4{bounds.center[0], bounds.center[1], bounds.center[2], safeRadius};
                desc.coneApexAndCutoff = Vec4{bounds.cone_apex[0], bounds.cone_apex[1], bounds.cone_apex[2], safeCutoff};
                desc.coneAxisAndPad    = Vec4{bounds.cone_axis[0], bounds.cone_axis[1], bounds.cone_axis[2], 0.0f};

                result.meshletVertices.insert(result.meshletVertices.end(),
                                              tmpMeshletVertices.begin() + static_cast<std::ptrdiff_t>(vOff),
                                              tmpMeshletVertices.begin() + static_cast<std::ptrdiff_t>(vOff + vCnt));

                result.meshletTriangles.insert(result.meshletTriangles.end(),
                                               tmpMeshletTriangles.begin() + static_cast<std::ptrdiff_t>(tOff),
                                               tmpMeshletTriangles.begin() + static_cast<std::ptrdiff_t>(tOff + tCnt * 3U));

                // Pad meshletTriangles to a 4-byte boundary so every descriptor.triangleOffset % 4 == 0
                const usize rem = result.meshletTriangles.size() & 3U;
                if (rem != 0U) {
                    result.meshletTriangles.insert(result.meshletTriangles.end(), 4U - rem, 0U);
                }

                result.meshlets.push_back(desc);
            }

            MeshLodLevel lodLevel{};
            lodLevel.indexOffset   = indexOffset;
            lodLevel.indexCount    = indexCount;
            lodLevel.meshletOffset = meshletOffset;
            lodLevel.meshletCount  = static_cast<u32>(meshletCount);
            lodLevel.screenError   = perLodErrors[lodIdx];
            lodLevel.reserved      = 0U;
            result.lods.push_back(lodLevel);
        }

        if (!ValidateOptimizedMeshIntegrity(result, outError)) {
            return false;
        }

        outMesh = std::move(result);
        return true;
    } catch (...) {
        outMesh = OptimizedMeshData{};
        SetError(outError, "Unexpected exception while building optimized mesh.");
        return false;
    }
}

u32 SelectMeshLodByProjectedError(const OptimizedMeshData& mesh,
                                  f32 distanceToCamera,
                                  f32 worldScale,
                                  f32 fovYRadians,
                                  f32 viewportHeightPixels,
                                  f32 maxPixelError,
                                  u32 previousLod,
                                  f32 hysteresis) noexcept {
    if (mesh.lods.size() <= 1U) {
        return 0U;
    }

    if (!std::isfinite(distanceToCamera) || !std::isfinite(worldScale) ||
        !std::isfinite(fovYRadians) || !std::isfinite(viewportHeightPixels) ||
        !std::isfinite(maxPixelError)) {
        return 0U;
    }

    const f32 distance     = std::max(distanceToCamera, kMinCameraDistance);
    const f32 scale        = std::max(std::fabs(worldScale), 0.0f);
    const f32 fov          = std::clamp(fovYRadians, 1e-3f, kPi - 1e-3f);
    const f32 viewportH    = std::max(viewportHeightPixels, 1.0f);
    const f32 allowedError = std::max(maxPixelError, 0.0f);
    const f32 hyst         = std::isfinite(hysteresis) ? std::clamp(hysteresis, 0.0f, 0.95f) : 0.0f;

    const f32 tanHalfFov = std::tan(fov * 0.5f);
    if (!std::isfinite(tanHalfFov) || tanHalfFov <= 1e-6f) {
        return 0U;
    }

    const f32 projFactor       = viewportH / (2.0f * tanHalfFov);
    const u32 maxLodIdx        = static_cast<u32>(mesh.lods.size() - 1U);
    const u32 prevLod          = std::min(previousLod, maxLodIdx);
    const f32 coarsenThreshold = allowedError * (1.0f - hyst);
    const f32 keepThreshold    = allowedError * (1.0f + hyst);

    u32 selectedLod = 0U;
    for (u32 lod = 1U; lod <= maxLodIdx; ++lod) {
        const f32 screenErr = mesh.lods[lod].screenError;
        if (!std::isfinite(screenErr) || screenErr < 0.0f) {
            break;
        }
        const f32 lodErrorPixels = (screenErr * scale / distance) * projFactor;
        const f32 threshold      = (lod > prevLod) ? coarsenThreshold : keepThreshold;
        if (lodErrorPixels <= threshold) {
            selectedLod = lod;
        } else {
            break;
        }
    }

    return selectedLod;
}

bool ValidateOptimizedMeshIntegrity(const OptimizedMeshData& mesh,
                                    std::string* outError) noexcept {
    ClearError(outError);

    try {
        if (mesh.vertices.empty()) {
            SetError(outError, "Optimized mesh has no vertices.");
            return false;
        }
        if (mesh.lodIndices.empty()) {
            SetError(outError, "Optimized mesh has no LOD indices.");
            return false;
        }
        if (mesh.lods.empty() || mesh.lods.size() > kMaxMeshLodLevels) {
            SetError(outError, "Optimized mesh LOD count is out of valid range [1, kMaxMeshLodLevels].");
            return false;
        }
        if (mesh.meshlets.empty()) {
            SetError(outError, "Optimized mesh has no meshlets.");
            return false;
        }
        if (mesh.meshletVertices.empty()) {
            SetError(outError, "Optimized mesh has no meshlet vertex references.");
            return false;
        }
        if (mesh.meshletTriangles.empty() || (mesh.meshletTriangles.size() % 4U) != 0U) {
            SetError(outError, "Optimized mesh triangle buffer is empty or not 4-byte aligned.");
            return false;
        }
        if (!mesh.localBounds.IsValid() ||
            !IsFiniteVec3(mesh.localBounds.min) ||
            !IsFiniteVec3(mesh.localBounds.max)) {
            SetError(outError, "Optimized mesh local AABB is invalid or non-finite.");
            return false;
        }
        if (!IsFiniteVec4(mesh.boundingSphere) || mesh.boundingSphere.w < 0.0f) {
            SetError(outError, "Optimized mesh bounding sphere is non-finite or has negative radius.");
            return false;
        }

        const usize vertexCount = mesh.vertices.size();
        for (usize i = 0U; i < vertexCount; ++i) {
            if (!IsFiniteVec3(mesh.vertices[i].position)) {
                SetError(outError, "Optimized mesh contains a vertex with non-finite position.");
                return false;
            }
        }

        const usize totalLodIndices  = mesh.lodIndices.size();
        const usize totalMeshlets    = mesh.meshlets.size();
        const usize totalMeshletVert = mesh.meshletVertices.size();
        const usize totalMeshletTris = mesh.meshletTriangles.size();

        for (usize lodIdx = 0U; lodIdx < mesh.lods.size(); ++lodIdx) {
            const MeshLodLevel& lod = mesh.lods[lodIdx];

            if (lod.indexCount == 0U || (lod.indexCount % 3U) != 0U) {
                SetError(outError, "LOD indexCount is zero or not a multiple of 3.");
                return false;
            }
            if (static_cast<u64>(lod.indexOffset) + static_cast<u64>(lod.indexCount) >
                static_cast<u64>(totalLodIndices)) {
                SetError(outError, "LOD index range exceeds lodIndices buffer size.");
                return false;
            }
            if (lod.meshletCount == 0U) {
                SetError(outError, "LOD has zero meshlets.");
                return false;
            }
            if (static_cast<u64>(lod.meshletOffset) + static_cast<u64>(lod.meshletCount) >
                static_cast<u64>(totalMeshlets)) {
                SetError(outError, "LOD meshlet range exceeds meshlets buffer size.");
                return false;
            }
            if (!std::isfinite(lod.screenError) || lod.screenError < 0.0f) {
                SetError(outError, "LOD screenError is negative or non-finite.");
                return false;
            }
            if (lodIdx == 0U && lod.screenError != 0.0f) {
                SetError(outError, "LOD0 screenError must be exactly 0.0f.");
                return false;
            }
            if (lodIdx > 0U && lod.screenError < mesh.lods[lodIdx - 1U].screenError) {
                SetError(outError, "LOD screenError must be monotonic non-decreasing.");
                return false;
            }

            const usize idxBegin = static_cast<usize>(lod.indexOffset);
            const usize idxEnd   = idxBegin + static_cast<usize>(lod.indexCount);
            for (usize i = idxBegin; i < idxEnd; ++i) {
                if (static_cast<usize>(mesh.lodIndices[i]) >= vertexCount) {
                    SetError(outError, "LOD index references vertex out of bounds.");
                    return false;
                }
            }

            u64         reconstructedTriangles = 0ULL;
            const usize mBegin                 = static_cast<usize>(lod.meshletOffset);
            const usize mEnd                   = mBegin + static_cast<usize>(lod.meshletCount);

            for (usize mIdx = mBegin; mIdx < mEnd; ++mIdx) {
                const MeshletDescriptor& desc = mesh.meshlets[mIdx];

                if (desc.vertexCount == 0U || desc.vertexCount > kMaxMeshletVertices) {
                    SetError(outError, "Meshlet vertexCount is out of valid range [1, kMaxMeshletVertices].");
                    return false;
                }
                if (desc.triangleCount == 0U || desc.triangleCount > kMaxMeshletTriangles) {
                    SetError(outError, "Meshlet triangleCount is out of valid range [1, kMaxMeshletTriangles].");
                    return false;
                }
                if ((desc.triangleOffset % 4U) != 0U) {
                    SetError(outError, "Meshlet triangleOffset is not 4-byte aligned.");
                    return false;
                }
                if (static_cast<u64>(desc.vertexOffset) + static_cast<u64>(desc.vertexCount) >
                    static_cast<u64>(totalMeshletVert)) {
                    SetError(outError, "Meshlet vertex slice exceeds meshletVertices buffer size.");
                    return false;
                }
                if (static_cast<u64>(desc.triangleOffset) + static_cast<u64>(desc.triangleCount) * 3ULL >
                    static_cast<u64>(totalMeshletTris)) {
                    SetError(outError, "Meshlet triangle slice exceeds meshletTriangles buffer size.");
                    return false;
                }
                if (!IsFiniteVec4(desc.boundingSphere) || desc.boundingSphere.w < 0.0f) {
                    SetError(outError, "Meshlet boundingSphere is non-finite or has negative radius.");
                    return false;
                }
                if (!IsFiniteVec4(desc.coneApexAndCutoff) || !IsFiniteVec4(desc.coneAxisAndPad)) {
                    SetError(outError, "Meshlet normal cone parameters contain non-finite values.");
                    return false;
                }

                const usize mvBegin = static_cast<usize>(desc.vertexOffset);
                const usize mvEnd   = mvBegin + static_cast<usize>(desc.vertexCount);
                for (usize v = mvBegin; v < mvEnd; ++v) {
                    if (static_cast<usize>(mesh.meshletVertices[v]) >= vertexCount) {
                        SetError(outError, "Meshlet global vertex reference is out of vertex buffer bounds.");
                        return false;
                    }
                }

                const usize mtBegin = static_cast<usize>(desc.triangleOffset);
                const usize mtEnd   = mtBegin + static_cast<usize>(desc.triangleCount) * 3U;
                for (usize t = mtBegin; t < mtEnd; ++t) {
                    if (static_cast<u32>(mesh.meshletTriangles[t]) >= desc.vertexCount) {
                        SetError(outError, "Meshlet local triangle index exceeds meshlet vertexCount.");
                        return false;
                    }
                }

                reconstructedTriangles += static_cast<u64>(desc.triangleCount);
            }

            if (reconstructedTriangles != static_cast<u64>(lod.indexCount / 3U)) {
                SetError(outError, "Sum of meshlet triangle counts does not match LOD triangle count.");
                return false;
            }
        }

        return true;
    } catch (...) {
        SetError(outError, "Unexpected exception while validating optimized mesh integrity.");
        return false;
    }
}

} // namespace ixion
