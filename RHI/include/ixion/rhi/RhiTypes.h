#pragma once

#include "ixion/core/Types.h"
#include "ixion/platform/PlatformTypes.h"

#include <span>

namespace ixion {

enum class RhiBackend : u8 {
    Null = 0,
    Vulkan,
    GLES31
};

enum class RhiResult : u8 {
    Success = 0,
    Suboptimal,
    OutOfDate,
    Minimized,
    Error
};

enum class RhiFormat : u8 {
    Unknown = 0,
    BGRA8_SRGB,
    RGBA8_SRGB,
    RGBA8_UNORM,
    D32_FLOAT,
    D24_UNORM_S8_UINT,
    R32G32_FLOAT,
    R32G32B32_FLOAT,
    R32G32B32A32_FLOAT
};

enum class RhiBufferUsage : u32 {
    None        = 0,
    Vertex      = 1U << 0,
    Index       = 1U << 1,
    Uniform     = 1U << 2,
    Storage     = 1U << 3,
    TransferSrc = 1U << 4,
    TransferDst = 1U << 5
};

constexpr RhiBufferUsage operator|(RhiBufferUsage a, RhiBufferUsage b) noexcept {
    return static_cast<RhiBufferUsage>(static_cast<u32>(a) | static_cast<u32>(b));
}

constexpr RhiBufferUsage operator&(RhiBufferUsage a, RhiBufferUsage b) noexcept {
    return static_cast<RhiBufferUsage>(static_cast<u32>(a) & static_cast<u32>(b));
}

constexpr bool HasFlag(RhiBufferUsage mask, RhiBufferUsage flag) noexcept {
    return (static_cast<u32>(mask) & static_cast<u32>(flag)) != 0U;
}

enum class RhiMemoryUsage : u8 {
    GpuOnly = 0, // Device-local (staging on discrete GPUs, direct upload when UMA allows)
    CpuToGpu,    // Host-visible sequential write (dynamic UBOs / staging)
    GpuToCpu     // Host-visible readback
};

enum class RhiTextureUsage : u32 {
    None            = 0,
    Sampled         = 1U << 0,
    ColorAttachment = 1U << 1,
    DepthStencil    = 1U << 2,
    Storage         = 1U << 3,
    TransferSrc     = 1U << 4,
    TransferDst     = 1U << 5
};

constexpr RhiTextureUsage operator|(RhiTextureUsage a, RhiTextureUsage b) noexcept {
    return static_cast<RhiTextureUsage>(static_cast<u32>(a) | static_cast<u32>(b));
}

constexpr RhiTextureUsage operator&(RhiTextureUsage a, RhiTextureUsage b) noexcept {
    return static_cast<RhiTextureUsage>(static_cast<u32>(a) & static_cast<u32>(b));
}

constexpr bool HasFlag(RhiTextureUsage mask, RhiTextureUsage flag) noexcept {
    return (static_cast<u32>(mask) & static_cast<u32>(flag)) != 0U;
}

enum class RhiShaderStage : u8 {
    Vertex = 0,
    Fragment,
    Compute
};

enum class RhiPrimitiveTopology : u8 {
    TriangleList = 0,
    LineList
};

enum class RhiCullMode : u8 {
    None = 0,
    Front,
    Back
};

enum class RhiFrontFace : u8 {
    CounterClockwise = 0, // glTF 2.0 default
    Clockwise
};

// Explicit Load/Store ops from day one to preserve TBDR bandwidth on Jetson/Quest 2/V710
enum class RhiLoadOp : u8 {
    Load = 0,
    Clear,
    DontCare
};

enum class RhiStoreOp : u8 {
    Store = 0,
    DontCare
};

enum class RhiPresentMode : u8 {
    Fifo = 0,
    Mailbox,
    Immediate
};

template <typename Tag>
struct RhiHandle {
    u32 index      = 0;
    u32 generation = 0; // 0 == invalid/null handle

    constexpr bool IsValid() const noexcept { return generation != 0U; }
    constexpr bool operator==(const RhiHandle&) const noexcept = default;
};

struct BufferTag {};
struct TextureTag {};
struct ShaderTag {};
struct PipelineTag {};

using RhiBufferHandle   = RhiHandle<BufferTag>;
using RhiTextureHandle  = RhiHandle<TextureTag>;
using RhiShaderHandle   = RhiHandle<ShaderTag>;
using RhiPipelineHandle = RhiHandle<PipelineTag>;

static_assert(sizeof(RhiBufferHandle) == 8 && alignof(RhiBufferHandle) == 4, "Unexpected RhiHandle layout");

struct RhiDeviceDesc {
    RhiBackend  preferredBackend  = RhiBackend::Vulkan;
    const char* appName           = "Ixion Engine";
    bool        enableValidation  = true;
    bool        preferDiscreteGpu = true;
};

struct RhiSwapchainDesc {
    NativeWindowHandle windowHandle{};
    u32                width           = 1280;
    u32                height          = 720;
    RhiPresentMode     presentMode     = RhiPresentMode::Mailbox;
    RhiFormat          preferredFormat = RhiFormat::BGRA8_SRGB;
};

struct RhiBufferDesc {
    usize          sizeBytes   = 0;
    RhiBufferUsage usage       = RhiBufferUsage::None;
    RhiMemoryUsage memoryUsage = RhiMemoryUsage::GpuOnly;
    const char*    debugName   = nullptr;
};

struct RhiTextureDesc {
    u32             width     = 0;
    u32             height    = 0;
    u32             mipLevels = 1;
    RhiFormat       format    = RhiFormat::RGBA8_SRGB;
    RhiTextureUsage usage     = RhiTextureUsage::Sampled;
    const char*     debugName = nullptr;
};

struct RhiShaderDesc {
    RhiShaderStage      stage      = RhiShaderStage::Vertex;
    std::span<const u32> spirvCode{};
    const char*         entryPoint = "main";
    const char*         debugName  = nullptr;
};

struct RhiVertexBinding {
    u32  binding     = 0;
    u32  stride      = 0;
    bool perInstance = false;
};

struct RhiVertexAttribute {
    u32       location = 0;
    u32       binding  = 0;
    RhiFormat format   = RhiFormat::R32G32B32_FLOAT;
    u32       offset   = 0;
};

struct RhiGraphicsPipelineDesc {
    RhiShaderHandle                     vertexShader{};
    RhiShaderHandle                     fragmentShader{};
    std::span<const RhiVertexBinding>   vertexBindings{};
    std::span<const RhiVertexAttribute> vertexAttributes{};
    RhiPrimitiveTopology                topology         = RhiPrimitiveTopology::TriangleList;
    RhiCullMode                         cullMode         = RhiCullMode::Back;
    RhiFrontFace                        frontFace        = RhiFrontFace::CounterClockwise;
    RhiFormat                           colorFormat      = RhiFormat::BGRA8_SRGB;
    RhiFormat                           depthFormat      = RhiFormat::Unknown;
    bool                                depthTestEnable  = false;
    bool                                depthWriteEnable = false;
    const char*                         debugName        = nullptr;
};

struct RhiClearColor {
    f32 r = 0.08f;
    f32 g = 0.09f;
    f32 b = 0.11f;
    f32 a = 1.0f;
};

struct RhiViewport {
    f32 x        = 0.0f;
    f32 y        = 0.0f;
    f32 width    = 0.0f;
    f32 height   = 0.0f;
    f32 minDepth = 0.0f;
    f32 maxDepth = 1.0f;
};

struct RhiRect2D {
    i32 x      = 0;
    i32 y      = 0;
    u32 width  = 0;
    u32 height = 0;
};

class IRhiSwapchain;

struct RhiRenderPassBeginDesc {
    IRhiSwapchain* swapchain           = nullptr;
    u32            swapchainImageIndex = 0;
    RhiLoadOp      colorLoadOp         = RhiLoadOp::Clear;
    RhiStoreOp     colorStoreOp        = RhiStoreOp::Store;
    RhiClearColor  clearColor{};
};

struct RhiResourceStats {
    u32   liveBuffers       = 0;
    u32   liveTextures      = 0;
    u32   liveShaders       = 0;
    u32   livePipelines     = 0;
    usize allocatedGpuBytes = 0;

    bool HasLeaks() const noexcept {
        return liveBuffers != 0 || liveTextures != 0 || liveShaders != 0 || livePipelines != 0;
    }
};

constexpr u32 kSpirvMagicNumber = 0x07230203U;

const char* ToString(RhiBackend backend) noexcept;
const char* ToString(RhiResult result) noexcept;
const char* ToString(RhiFormat format) noexcept;

} // namespace ixion