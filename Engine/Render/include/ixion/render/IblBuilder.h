#pragma once

#include <ixion/core/Types.h>
#include <ixion/engine/MeshData.h>
#include <ixion/rhi/IRhiDevice.h>

#include <span>

namespace ixion {

struct alignas(16) GpuIblParams {
    f32 intensity        = 1.0f;
    f32 maxReflectionLod = 4.0f;
    u32 enabled          = 1U;
    u32 padding          = 0U;
};

static_assert(sizeof(GpuIblParams) == 16 && alignof(GpuIblParams) == 16,
              "Unexpected GpuIblParams layout");

struct IblBuildDesc {
    u32 envCubemapSize     = 256U;
    u32 irradianceSize     = 32U;
    u32 prefilterSize      = 128U;
    u32 prefilterMipLevels = 5U;
    u32 brdfLutSize        = 256U;
};

struct IblShaderBytecode {
    std::span<const u32> brdfLutSpirv{};
    std::span<const u32> equirectToCubeSpirv{};
    std::span<const u32> irradianceSpirv{};
    std::span<const u32> prefilterSpirv{};
};

struct IblResources {
    RhiTextureHandle brdfLut{};
    RhiTextureHandle envCubemap{};
    RhiTextureHandle irradianceMap{};
    RhiTextureHandle prefilteredEnvMap{};
    RhiSamplerHandle cubeSampler{};
    RhiSamplerHandle lutSampler{};
    u32              prefilterMipLevels = 5U;

    bool IsValid() const noexcept {
        return brdfLut.IsValid() &&
               envCubemap.IsValid() &&
               irradianceMap.IsValid() &&
               prefilteredEnvMap.IsValid() &&
               cubeSampler.IsValid() &&
               lutSampler.IsValid() &&
               prefilterMipLevels >= 1U;
    }

    void Destroy(IRhiDevice& device) noexcept;
};

class IblBuilder {
public:
    static bool BuildFromHdrImage(IRhiDevice& device,
                                  const HdrImageData& hdrImage,
                                  const IblBuildDesc& desc,
                                  const IblShaderBytecode& shaders,
                                  IblResources& outIbl) noexcept;
};

} // namespace ixion
