#pragma once

#include <ixion/core/Types.h>
#include <ixion/rhi/RhiTypes.h>

#include <array>

namespace ixion {

template <typename Tag>
struct RgHandle {
    u32 index      = 0U;
    u32 generation = 0U;

    constexpr bool IsValid() const noexcept { return generation != 0U; }
    constexpr bool operator==(const RgHandle&) const noexcept = default;
};

struct RgTextureTag {};
struct RgBufferTag {};

using RgTextureHandle = RgHandle<RgTextureTag>;
using RgBufferHandle  = RgHandle<RgBufferTag>;

static_assert(sizeof(RgTextureHandle) == 8 && alignof(RgTextureHandle) == 4,
              "Unexpected RgTextureHandle layout");
static_assert(sizeof(RgBufferHandle) == 8 && alignof(RgBufferHandle) == 4,
              "Unexpected RgBufferHandle layout");

enum class RgPassType : u8 {
    Graphics = 0,
    Compute,
    Transfer
};

enum class RgTextureUsage : u8 {
    SampledVertex = 0,
    SampledFragment,
    SampledCompute,
    SampledGraphics,
    StorageReadCompute,
    StorageWriteCompute,
    StorageReadWriteCompute,
    ColorAttachment,
    DepthAttachment,
    DepthReadOnly,
    TransferSrc,
    TransferDst
};

enum class RgBufferUsage : u8 {
    UniformVertex = 0,
    UniformFragment,
    UniformGraphics,
    UniformCompute,
    StorageReadVertex,
    StorageReadFragment,
    StorageReadGraphics,     // AllGraphics / ShaderRead (Task, Mesh, Vertex, Fragment)
    StorageReadMeshPipeline,
    StorageReadCompute,
    StorageWriteCompute,
    StorageReadWriteCompute,
    Vertex,
    Index,
    Indirect,
    IndirectRead,
    TransferSrc,
    TransferDst,
    TransferRead,
    TransferWrite
};

constexpr u32 kRgMaxPasses         = 64U;
constexpr u32 kRgMaxResources      = 128U;
constexpr u32 kRgMaxFramesInFlight = 2U;

struct RgPassTiming {
    const char* passName  = nullptr;
    f64         gpuTimeMs = 0.0;
    bool        valid     = false;
};

struct RgCompiledStats {
    u32   totalPasses                = 0U;
    u32   executedPasses             = 0U;
    u32   culledPasses               = 0U;
    u32   bufferBarrierCount         = 0U;
    u32   textureBarrierCount        = 0U;
    u32   transientTexturesAllocated = 0U;
    u32   transientTexturesAliased   = 0U;
    u32   transientBuffersAllocated  = 0U;
    u32   transientBuffersAliased    = 0U;
    usize arenaUsedBytes             = 0U;
};

struct RgCompiledPassInfo {
    const char* name                                        = nullptr;
    RgPassType  type                                        = RgPassType::Graphics;
    u32         executionOrder                              = 0U;
    bool        culled                                      = false;
    u32         bufferBarriersBefore                        = 0U;
    u32         textureBarriersBefore                       = 0U;
    std::array<RhiLoadOp, kMaxColorAttachments>  colorLoadOps{};
    std::array<RhiStoreOp, kMaxColorAttachments> colorStoreOps{};
    u32         colorAttachmentCount                        = 0U;
    bool        hasDepthAttachment                          = false;
    RhiLoadOp   depthLoadOp                                 = RhiLoadOp::Clear;
    RhiStoreOp  depthStoreOp                                = RhiStoreOp::DontCare;
    bool        usesSwapchain                               = false;
};

} // namespace ixion
