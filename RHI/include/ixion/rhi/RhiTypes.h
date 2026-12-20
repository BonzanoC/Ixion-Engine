#pragma once

#include "ixion/core/Types.h"
#include "ixion/platform/PlatformTypes.h"

#include <array>
#include <span>
#include <type_traits>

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
    R32G32B32A32_FLOAT,
    RGBA16_FLOAT,
    R16G16_FLOAT,
    RGBA32_FLOAT,
    R32_FLOAT,
    BC7_SRGB,
    BC7_UNORM,
    ASTC_4x4_SRGB,
    ASTC_4x4_UNORM,
    ASTC_6x6_SRGB,
    ASTC_6x6_UNORM,
    ASTC_8x8_SRGB,
    ASTC_8x8_UNORM
};

enum class RhiBufferUsage : u32 {
    None        = 0,
    Vertex      = 1U << 0,
    Index       = 1U << 1,
    Uniform     = 1U << 2,
    Storage     = 1U << 3,
    TransferSrc = 1U << 4,
    TransferDst = 1U << 5,
    Indirect    = 1U << 6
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
    Compute,
    Task,
    Mesh
};

enum class RhiShaderStageFlags : u32 {
    None     = 0,
    Vertex   = 1U << 0,
    Fragment = 1U << 1,
    Compute  = 1U << 2,
    Task     = 1U << 3,
    Mesh     = 1U << 4
};

constexpr RhiShaderStageFlags operator|(RhiShaderStageFlags a, RhiShaderStageFlags b) noexcept {
    return static_cast<RhiShaderStageFlags>(static_cast<u32>(a) | static_cast<u32>(b));
}

constexpr RhiShaderStageFlags operator&(RhiShaderStageFlags a, RhiShaderStageFlags b) noexcept {
    return static_cast<RhiShaderStageFlags>(static_cast<u32>(a) & static_cast<u32>(b));
}

constexpr bool HasFlag(RhiShaderStageFlags mask, RhiShaderStageFlags flag) noexcept {
    return (static_cast<u32>(mask) & static_cast<u32>(flag)) != 0U;
}

enum class RhiFilterMode : u8 {
    Nearest = 0,
    Linear
};

enum class RhiAddressMode : u8 {
    Repeat = 0,
    ClampToEdge
};

enum class RhiTextureType : u8 {
    Texture2D = 0,
    Texture2DArray,
    TextureCube
};

enum class RhiCompareOp : u8 {
    Never = 0,
    Less,
    Equal,
    LessOrEqual,
    Greater,
    NotEqual,
    GreaterOrEqual,
    Always
};

enum class RhiTextureLayout : u8 {
    Undefined = 0,
    General,
    ColorAttachment,
    DepthStencilAttachment,
    DepthStencilReadOnly,
    ShaderReadOnly,
    TransferSrc,
    TransferDst,
    PresentSrc
};

enum class RhiPipelineStageFlags : u32 {
    None                  = 0,
    TopOfPipe             = 1U << 0,
    DrawIndirect          = 1U << 1,
    VertexInput           = 1U << 2,
    VertexShader          = 1U << 3,
    FragmentShader        = 1U << 4,
    EarlyFragmentTests    = 1U << 5,
    LateFragmentTests     = 1U << 6,
    ColorAttachmentOutput = 1U << 7,
    ComputeShader         = 1U << 8,
    Transfer              = 1U << 9,
    BottomOfPipe          = 1U << 10,
    Host                  = 1U << 11,
    AllGraphics           = 1U << 12,
    AllCommands           = 1U << 13,
    TaskShader            = 1U << 14,
    MeshShader            = 1U << 15
};

constexpr RhiPipelineStageFlags operator|(RhiPipelineStageFlags a, RhiPipelineStageFlags b) noexcept {
    return static_cast<RhiPipelineStageFlags>(static_cast<u32>(a) | static_cast<u32>(b));
}

constexpr RhiPipelineStageFlags operator&(RhiPipelineStageFlags a, RhiPipelineStageFlags b) noexcept {
    return static_cast<RhiPipelineStageFlags>(static_cast<u32>(a) & static_cast<u32>(b));
}

constexpr bool HasFlag(RhiPipelineStageFlags mask, RhiPipelineStageFlags flag) noexcept {
    return (static_cast<u32>(mask) & static_cast<u32>(flag)) != 0U;
}

enum class RhiAccessFlags : u32 {
    None                        = 0,
    IndirectCommandRead         = 1U << 0,
    VertexAttributeRead         = 1U << 1,
    IndexRead                   = 1U << 2,
    UniformRead                 = 1U << 3,
    ShaderRead                  = 1U << 4,
    ShaderWrite                 = 1U << 5,
    ColorAttachmentRead         = 1U << 6,
    ColorAttachmentWrite        = 1U << 7,
    DepthStencilAttachmentRead  = 1U << 8,
    DepthStencilAttachmentWrite = 1U << 9,
    TransferRead                = 1U << 10,
    TransferWrite               = 1U << 11,
    HostRead                    = 1U << 12,
    HostWrite                   = 1U << 13
};

constexpr RhiAccessFlags operator|(RhiAccessFlags a, RhiAccessFlags b) noexcept {
    return static_cast<RhiAccessFlags>(static_cast<u32>(a) | static_cast<u32>(b));
}

constexpr RhiAccessFlags operator&(RhiAccessFlags a, RhiAccessFlags b) noexcept {
    return static_cast<RhiAccessFlags>(static_cast<u32>(a) & static_cast<u32>(b));
}

constexpr bool HasFlag(RhiAccessFlags mask, RhiAccessFlags flag) noexcept {
    return (static_cast<u32>(mask) & static_cast<u32>(flag)) != 0U;
}

enum class RhiDescriptorType : u8 {
    UniformBuffer = 0,
    StorageBuffer,
    CombinedImageSampler,
    StorageImage
};

enum class RhiDescriptorBindingFlags : u32 {
    None            = 0,
    PartiallyBound  = 1U << 0,
    UpdateAfterBind = 1U << 1
};

constexpr RhiDescriptorBindingFlags operator|(RhiDescriptorBindingFlags a, RhiDescriptorBindingFlags b) noexcept {
    return static_cast<RhiDescriptorBindingFlags>(static_cast<u32>(a) | static_cast<u32>(b));
}

constexpr RhiDescriptorBindingFlags operator&(RhiDescriptorBindingFlags a, RhiDescriptorBindingFlags b) noexcept {
    return static_cast<RhiDescriptorBindingFlags>(static_cast<u32>(a) & static_cast<u32>(b));
}

constexpr bool HasFlag(RhiDescriptorBindingFlags mask, RhiDescriptorBindingFlags flag) noexcept {
    return (static_cast<u32>(mask) & static_cast<u32>(flag)) != 0U;
}

enum class RhiPipelineBindPoint : u8 {
    Graphics = 0,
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

enum class RhiBlendMode : u8 {
    None = 0,
    Alpha
};

enum class RhiPolygonMode : u8 {
    Fill = 0,
    Line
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
struct SamplerTag {};
struct DescriptorSetLayoutTag {};
struct DescriptorSetTag {};
struct QueryPoolTag {};

using RhiBufferHandle              = RhiHandle<BufferTag>;
using RhiTextureHandle             = RhiHandle<TextureTag>;
using RhiShaderHandle              = RhiHandle<ShaderTag>;
using RhiPipelineHandle            = RhiHandle<PipelineTag>;
using RhiSamplerHandle             = RhiHandle<SamplerTag>;
using RhiDescriptorSetLayoutHandle = RhiHandle<DescriptorSetLayoutTag>;
using RhiDescriptorSetHandle       = RhiHandle<DescriptorSetTag>;
using RhiQueryPoolHandle           = RhiHandle<QueryPoolTag>;

static_assert(sizeof(RhiBufferHandle) == 8 && alignof(RhiBufferHandle) == 4, "Unexpected RhiHandle layout");
static_assert(sizeof(RhiSamplerHandle) == 8 && alignof(RhiSamplerHandle) == 4, "Unexpected RhiSamplerHandle layout");
static_assert(sizeof(RhiDescriptorSetLayoutHandle) == 8 && alignof(RhiDescriptorSetLayoutHandle) == 4, "Unexpected RhiDescriptorSetLayoutHandle layout");
static_assert(sizeof(RhiDescriptorSetHandle) == 8 && alignof(RhiDescriptorSetHandle) == 4, "Unexpected RhiDescriptorSetHandle layout");
static_assert(sizeof(RhiQueryPoolHandle) == 8 && alignof(RhiQueryPoolHandle) == 4, "Unexpected RhiQueryPoolHandle layout");

constexpr u32 kMaxDescriptorBindingsPerSet      = 16U;
constexpr u32 kMaxDescriptorSetsPerPipeline     = 4U;
constexpr u32 kMaxPushConstantRangesPerPipeline = 4U;
constexpr u32 kMaxPushConstantSizeBytes         = 128U;
constexpr u32 kPushConstantAlignmentBytes       = 4U;
constexpr u32 kMaxColorAttachments              = 4U;
constexpr u32 kDefaultMaxBindlessTextures       = 1024U;
constexpr u32 kAllSubresources                  = 0U;

struct RhiDeviceDesc {
    RhiBackend  preferredBackend  = RhiBackend::Vulkan;
    const char* appName           = "Ixion Engine";
    bool        enableValidation  = true;
    bool        preferDiscreteGpu = true;
};

struct RhiSwapchainDesc {
    NativeWindowHandle windowHandle{};
    u32                width                = 1280;
    u32                height               = 720;
    RhiPresentMode     presentMode          = RhiPresentMode::Mailbox;
    RhiFormat          preferredFormat      = RhiFormat::BGRA8_SRGB;
    bool               enableDepth          = false;
    RhiFormat          preferredDepthFormat = RhiFormat::D32_FLOAT;
};

struct RhiBufferDesc {
    usize          sizeBytes   = 0;
    RhiBufferUsage usage       = RhiBufferUsage::None;
    RhiMemoryUsage memoryUsage = RhiMemoryUsage::GpuOnly;
    const char*    debugName   = nullptr;
};

struct RhiTextureDesc {
    u32             width       = 0;
    u32             height      = 0;
    u32             mipLevels   = 1;
    RhiFormat       format      = RhiFormat::RGBA8_SRGB;
    RhiTextureUsage usage       = RhiTextureUsage::Sampled;
    const char*     debugName   = nullptr;
    RhiTextureType  type        = RhiTextureType::Texture2D;
    u32             arrayLayers = 1;
};

struct RhiTextureSubresourceRange {
    u32 baseMipLevel    = 0;
    u32 mipLevelCount   = 1; // 0 = kAllSubresources (remaining mip levels from baseMipLevel)
    u32 baseArrayLayer  = 0;
    u32 arrayLayerCount = 1; // 0 = kAllSubresources (remaining array layers from baseArrayLayer)
};

struct RhiBufferBarrier {
    RhiBufferHandle       buffer{};
    usize                 offset    = 0;
    usize                 size      = 0; // 0 = remaining buffer from offset
    RhiPipelineStageFlags srcStage  = RhiPipelineStageFlags::None;
    RhiAccessFlags        srcAccess = RhiAccessFlags::None;
    RhiPipelineStageFlags dstStage  = RhiPipelineStageFlags::None;
    RhiAccessFlags        dstAccess = RhiAccessFlags::None;
};

struct RhiTextureBarrier {
    RhiTextureHandle           texture{};
    RhiTextureLayout           oldLayout = RhiTextureLayout::Undefined;
    RhiTextureLayout           newLayout = RhiTextureLayout::Undefined;
    RhiPipelineStageFlags      srcStage  = RhiPipelineStageFlags::None;
    RhiAccessFlags             srcAccess = RhiAccessFlags::None;
    RhiPipelineStageFlags      dstStage  = RhiPipelineStageFlags::None;
    RhiAccessFlags             dstAccess = RhiAccessFlags::None;
    RhiTextureSubresourceRange subresource{};
};

struct RhiSamplerDesc {
    RhiFilterMode  minFilter     = RhiFilterMode::Linear;
    RhiFilterMode  magFilter     = RhiFilterMode::Linear;
    RhiAddressMode addressU      = RhiAddressMode::Repeat;
    RhiAddressMode addressV      = RhiAddressMode::Repeat;
    RhiAddressMode addressW      = RhiAddressMode::Repeat;
    f32            maxAnisotropy = 0.0f; // 0.0 = disabled
    const char*    debugName     = nullptr;
    bool           compareEnable = false;
    RhiCompareOp   compareOp     = RhiCompareOp::LessOrEqual;
};

struct RhiDescriptorBinding {
    u32                       binding = 0;
    RhiDescriptorType         type    = RhiDescriptorType::UniformBuffer;
    u32                       count   = 1;
    RhiShaderStageFlags       stages  = RhiShaderStageFlags::None;
    RhiDescriptorBindingFlags flags   = RhiDescriptorBindingFlags::None;
};

struct RhiDescriptorSetLayoutDesc {
    std::array<RhiDescriptorBinding, kMaxDescriptorBindingsPerSet> bindings{};
    u32         bindingCount        = 0;
    const char* debugName           = nullptr;
    bool        updateAfterBindPool = false;
};

struct RhiDescriptorWrite {
    RhiDescriptorSetHandle set{};
    u32                    binding         = 0;
    u32                    arrayElement    = 0;
    RhiDescriptorType      type            = RhiDescriptorType::UniformBuffer;

    RhiBufferHandle        buffer{};
    usize                  bufferOffset    = 0;
    usize                  bufferRange     = 0; // 0 = remaining buffer from bufferOffset

    RhiTextureHandle       texture{};
    RhiSamplerHandle       sampler{};
    u32                    mipLevel        = 0;
    u32                    baseArrayLayer  = 0;
    u32                    arrayLayerCount = 0; // 0 = remaining array layers from baseArrayLayer
    u32                    mipLevelCount   = 0; // 0 = kAllSubresources (remaining mips for sampled, 1 for storage)
};

struct RhiPushConstantRange {
    RhiShaderStageFlags stages = RhiShaderStageFlags::None;
    u32                 offset = 0;
    u32                 size   = 0;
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
    RhiShaderHandle                               vertexShader{};
    RhiShaderHandle                               fragmentShader{};
    std::span<const RhiVertexBinding>             vertexBindings{};
    std::span<const RhiVertexAttribute>           vertexAttributes{};
    std::span<const RhiDescriptorSetLayoutHandle> descriptorSetLayouts{};
    std::span<const RhiPushConstantRange>         pushConstantRanges{};
    RhiPrimitiveTopology                          topology         = RhiPrimitiveTopology::TriangleList;
    RhiCullMode                                   cullMode         = RhiCullMode::Back;
    RhiFrontFace                                  frontFace        = RhiFrontFace::CounterClockwise;
    RhiFormat                                     colorFormat      = RhiFormat::BGRA8_SRGB;
    RhiFormat                                     depthFormat      = RhiFormat::Unknown;
    bool                                          depthTestEnable  = false;
    bool                                          depthWriteEnable = false;
    const char*                                   debugName        = nullptr;
    RhiCompareOp                                  depthCompareOp   = RhiCompareOp::Less;
    bool                                          depthBiasEnable  = false;
    RhiBlendMode                                  blendMode        = RhiBlendMode::None;
    RhiPolygonMode                                polygonMode      = RhiPolygonMode::Fill;
};

struct RhiComputePipelineDesc {
    RhiShaderHandle                               computeShader{};
    std::span<const RhiDescriptorSetLayoutHandle> descriptorSetLayouts{};
    std::span<const RhiPushConstantRange>         pushConstantRanges{};
    const char*                                   debugName = nullptr;
};

struct RhiMeshPipelineDesc {
    RhiShaderHandle                               taskShader{};     // Optional
    RhiShaderHandle                               meshShader{};     // Required
    RhiShaderHandle                               fragmentShader{}; // Optional (empty for depth-only ZPrepass)
    std::span<const RhiDescriptorSetLayoutHandle> descriptorSetLayouts{};
    std::span<const RhiPushConstantRange>         pushConstantRanges{};
    RhiCullMode                                   cullMode         = RhiCullMode::Back;
    RhiFrontFace                                  frontFace        = RhiFrontFace::CounterClockwise;
    RhiPolygonMode                                polygonMode      = RhiPolygonMode::Fill;
    RhiBlendMode                                  blendMode        = RhiBlendMode::None;
    RhiFormat                                     colorFormat      = RhiFormat::BGRA8_SRGB;
    RhiFormat                                     depthFormat      = RhiFormat::Unknown;
    bool                                          depthTestEnable  = false;
    bool                                          depthWriteEnable = false;
    RhiCompareOp                                  depthCompareOp   = RhiCompareOp::Less;
    bool                                          depthBiasEnable  = false;
    const char*                                   debugName        = nullptr;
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

struct RhiDepthAttachmentDesc {
    bool       enableDepth  = false;
    RhiLoadOp  depthLoadOp  = RhiLoadOp::Clear;
    RhiStoreOp depthStoreOp = RhiStoreOp::DontCare;
    f32        clearDepth   = 1.0f;
};

struct RhiRenderPassColorAttachment {
    RhiTextureHandle texture{};
    u32              mipLevel   = 0;
    u32              arrayLayer = 0;
    RhiLoadOp        loadOp     = RhiLoadOp::Clear;
    RhiStoreOp       storeOp    = RhiStoreOp::Store;
    RhiClearColor    clearColor{};
};

struct RhiRenderPassDepthTarget {
    RhiTextureHandle texture{};
    u32              mipLevel   = 0;
    u32              arrayLayer = 0;
    RhiLoadOp        loadOp     = RhiLoadOp::Clear;
    RhiStoreOp       storeOp    = RhiStoreOp::DontCare;
    f32              clearDepth = 1.0f;
    bool             readOnly   = false;
};

struct RhiRenderPassBeginDesc {
    IRhiSwapchain*         swapchain           = nullptr;
    u32                    swapchainImageIndex = 0;
    RhiLoadOp              colorLoadOp         = RhiLoadOp::Clear;
    RhiStoreOp             colorStoreOp        = RhiStoreOp::Store;
    RhiClearColor          clearColor{};
    RhiDepthAttachmentDesc depth{};
    std::array<RhiRenderPassColorAttachment, kMaxColorAttachments> colorAttachments{};
    u32                      colorAttachmentCount = 0;
    RhiRenderPassDepthTarget depthAttachment{};
    u32                      renderWidth          = 0;
    u32                      renderHeight         = 0;
};

struct RhiQueryPoolDesc {
    u32         queryCount = 0;
    const char* debugName  = nullptr;
};

struct RhiDrawIndexedIndirectCommand {
    u32 indexCount    = 0;
    u32 instanceCount = 0;
    u32 firstIndex    = 0;
    i32 vertexOffset  = 0;
    u32 firstInstance = 0;
};
static_assert(sizeof(RhiDrawIndexedIndirectCommand) == 20 &&
                  alignof(RhiDrawIndexedIndirectCommand) == 4 &&
                  std::is_trivially_copyable_v<RhiDrawIndexedIndirectCommand>,
              "Unexpected RhiDrawIndexedIndirectCommand layout");

struct RhiDrawMeshTasksIndirectCommand {
    u32 groupCountX = 0;
    u32 groupCountY = 0;
    u32 groupCountZ = 0;
};
static_assert(sizeof(RhiDrawMeshTasksIndirectCommand) == 12 &&
                  alignof(RhiDrawMeshTasksIndirectCommand) == 4 &&
                  std::is_trivially_copyable_v<RhiDrawMeshTasksIndirectCommand>,
              "Unexpected RhiDrawMeshTasksIndirectCommand layout");

struct RhiResourceStats {
    u32   liveBuffers           = 0;
    u32   liveTextures          = 0;
    u32   liveShaders           = 0;
    u32   livePipelines         = 0;
    u32   liveSamplers          = 0;
    u32   liveDescriptorLayouts = 0;
    u32   liveDescriptorSets    = 0;
    u32   liveQueryPools        = 0;
    usize allocatedGpuBytes     = 0;

    bool HasLeaks() const noexcept {
        return liveBuffers != 0 ||
               liveTextures != 0 ||
               liveShaders != 0 ||
               livePipelines != 0 ||
               liveSamplers != 0 ||
               liveDescriptorLayouts != 0 ||
               liveDescriptorSets != 0 ||
               liveQueryPools != 0;
    }
};

constexpr u32 kSpirvMagicNumber = 0x07230203U;

const char* ToString(RhiBackend backend) noexcept;
const char* ToString(RhiResult result) noexcept;
const char* ToString(RhiFormat format) noexcept;
const char* ToString(RhiShaderStage stage) noexcept;

bool  IsCompressedFormat(RhiFormat format) noexcept;
bool  IsBcCompressedFormat(RhiFormat format) noexcept;
bool  IsAstcCompressedFormat(RhiFormat format) noexcept;
usize ComputeTextureMipSizeBytes(RhiFormat format, u32 width, u32 height) noexcept;

} // namespace ixion