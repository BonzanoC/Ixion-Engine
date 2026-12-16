#pragma once

#include <ixion/core/LinearAllocator.h>
#include <ixion/core/MemoryBudget.h>
#include <ixion/core/Types.h>
#include <ixion/render/RenderGraphTypes.h>
#include <ixion/render/TransientResourcePool.h>
#include <ixion/rhi/IRhiCommandList.h>
#include <ixion/rhi/IRhiDevice.h>
#include <ixion/rhi/IRhiSwapchain.h>

#include <array>
#include <new>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace ixion {

class RenderGraph;

struct RgEmptyPassData {};

class RgPassContext {
public:
    RgPassContext(const RenderGraph& graph, IRhiDevice& device, IRhiCommandList& cmd) noexcept
        : m_graph(graph)
        , m_device(device)
        , m_cmd(cmd)
    {}

    IRhiCommandList& GetCommandList() const noexcept { return m_cmd; }
    IRhiDevice&      GetDevice() const noexcept { return m_device; }

    RhiTextureHandle      GetTexture(RgTextureHandle handle) const noexcept;
    RhiBufferHandle       GetBuffer(RgBufferHandle handle) const noexcept;
    const RhiTextureDesc* GetTextureDesc(RgTextureHandle handle) const noexcept;
    const RhiBufferDesc*  GetBufferDesc(RgBufferHandle handle) const noexcept;

private:
    const RenderGraph& m_graph;
    IRhiDevice&        m_device;
    IRhiCommandList&   m_cmd;
};

class RgPassBuilder {
public:
    bool ReadTexture(RgTextureHandle handle,
                     RgTextureUsage usage,
                     RhiTextureSubresourceRange subresource = {}) noexcept;

    bool WriteTexture(RgTextureHandle handle,
                      RgTextureUsage usage,
                      RhiTextureSubresourceRange subresource = {},
                      RhiLoadOp loadOp = RhiLoadOp::Clear,
                      RhiClearColor clearColor = {},
                      f32 clearDepth = 1.0f) noexcept;

    bool ReadBuffer(RgBufferHandle handle, RgBufferUsage usage) noexcept;
    bool WriteBuffer(RgBufferHandle handle, RgBufferUsage usage) noexcept;

    void SetSideEffect(bool enabled = true) noexcept;

    bool IsValid() const noexcept { return m_valid; }

private:
    friend class RenderGraph;

    RgPassBuilder(RenderGraph& graph, u32 passIndex) noexcept
        : m_graph(graph)
        , m_passIndex(passIndex)
    {}

    RenderGraph& m_graph;
    u32          m_passIndex = 0U;
    bool         m_valid     = true;
};

class RenderGraph {
public:
    explicit RenderGraph(IRhiDevice& device,
                         usize arenaCapacityBytes = Kilobytes(256),
                         MemoryBudget* memoryBudget = nullptr) noexcept;
    ~RenderGraph();

    RenderGraph(const RenderGraph&)            = delete;
    RenderGraph& operator=(const RenderGraph&) = delete;
    RenderGraph(RenderGraph&&)                 = delete;
    RenderGraph& operator=(RenderGraph&&)      = delete;

    void Reset() noexcept;
    void Shutdown() noexcept;
    void PurgeTransientPool() noexcept;
    void EnableGpuTimestamps(bool enabled) noexcept;

    RgTextureHandle CreateTexture(const char* name, const RhiTextureDesc& desc) noexcept;
    RgBufferHandle  CreateBuffer(const char* name, const RhiBufferDesc& desc) noexcept;

    RgTextureHandle ImportTexture(const char* name,
                                  RhiTextureHandle physicalHandle,
                                  const RhiTextureDesc& desc,
                                  RhiTextureLayout initialLayout,
                                  RhiTextureLayout finalLayout = RhiTextureLayout::Undefined) noexcept;

    RgTextureHandle ImportSwapchain(const char* name,
                                    IRhiSwapchain* swapchain,
                                    u32 imageIndex) noexcept;

    RgBufferHandle ImportBuffer(const char* name,
                                RhiBufferHandle physicalHandle,
                                const RhiBufferDesc& desc,
                                RhiPipelineStageFlags initialStage = RhiPipelineStageFlags::None,
                                RhiAccessFlags initialAccess = RhiAccessFlags::None) noexcept;

    template <typename PassData, typename SetupFn, typename ExecuteFn>
    bool AddPass(const char* name,
                 RgPassType type,
                 SetupFn&& setup,
                 ExecuteFn&& execute) noexcept {
        static_assert(std::is_trivially_destructible_v<PassData>,
                      "RenderGraph PassData must be trivially destructible");
        using DecayedExecuteFn = std::decay_t<ExecuteFn>;
        static_assert(std::is_trivially_destructible_v<DecayedExecuteFn>,
                      "RenderGraph ExecuteFn must be trivially destructible");

        u32 passIndex = 0U;
        if (!BeginPassRegistration(name, type, passIndex)) {
            return false;
        }

        void* dataMem = m_arena.Allocate(sizeof(PassData), alignof(PassData));
        void* fnMem   = m_arena.Allocate(sizeof(DecayedExecuteFn), alignof(DecayedExecuteFn));
        if (dataMem == nullptr || fnMem == nullptr) {
            CancelPassRegistration(passIndex);
            return false;
        }

        PassData*         passData = ::new (dataMem) PassData{};
        DecayedExecuteFn* fnObj    = ::new (fnMem) DecayedExecuteFn(std::forward<ExecuteFn>(execute));

        RgPassBuilder builder(*this, passIndex);
        bool setupOk = true;
        if constexpr (std::is_same_v<decltype(setup(builder, *passData)), bool>) {
            setupOk = setup(builder, *passData);
        } else {
            setup(builder, *passData);
        }

        if (!setupOk || !builder.IsValid()) {
            CancelPassRegistration(passIndex);
            return false;
        }

        ExecuteThunkFn thunk = [](const void* rawData, void* rawFn, const RgPassContext& ctx) noexcept {
            const PassData* dataPtr = static_cast<const PassData*>(rawData);
            DecayedExecuteFn* fnPtr = static_cast<DecayedExecuteFn*>(rawFn);
            (*fnPtr)(*dataPtr, ctx);
        };

        CommitPassRegistration(passIndex, passData, fnObj, thunk);
        return true;
    }

    template <typename SetupFn, typename ExecuteFn>
    bool AddPass(const char* name,
                 RgPassType type,
                 SetupFn&& setup,
                 ExecuteFn&& execute) noexcept {
        using DecayedExecuteFn = std::decay_t<ExecuteFn>;
        static_assert(std::is_trivially_destructible_v<DecayedExecuteFn>,
                      "RenderGraph ExecuteFn must be trivially destructible");

        auto wrappedSetup = [&setup](RgPassBuilder& builder, RgEmptyPassData& data) {
            if constexpr (std::is_invocable_v<SetupFn, RgPassBuilder&>) {
                (void)data;
                return setup(builder);
            } else {
                return setup(builder, data);
            }
        };

        struct WrappedExecute {
            DecayedExecuteFn fn;
            void operator()(const RgEmptyPassData& data, const RgPassContext& ctx) {
                if constexpr (std::is_invocable_v<DecayedExecuteFn&, const RgPassContext&>) {
                    (void)data;
                    fn(ctx);
                } else {
                    fn(data, ctx);
                }
            }
        };

        return AddPass<RgEmptyPassData>(name,
                                        type,
                                        wrappedSetup,
                                        WrappedExecute{std::forward<ExecuteFn>(execute)});
    }

    bool Compile() noexcept;
    bool Execute(IRhiCommandList& cmd, u32 frameIndex = 0U) noexcept;

    const RgCompiledStats&             GetCompiledStats() const noexcept { return m_stats; }
    std::span<const RgCompiledPassInfo> GetCompiledPasses() const noexcept {
        return std::span<const RgCompiledPassInfo>(m_compiledPasses.data(), m_compiledPassCount);
    }

    bool CollectGpuTimings(u32 completedFrameIndex, std::vector<RgPassTiming>& outTimings) noexcept;

    u32 GetTransientLiveTextureCount() const noexcept { return m_pool.GetLiveTextureCount(); }
    u32 GetTransientLiveBufferCount() const noexcept { return m_pool.GetLiveBufferCount(); }

private:
    friend class RgPassContext;
    friend class RgPassBuilder;

    static constexpr u32 kMaxAccessesPerPass = 32U;

    using ExecuteThunkFn = void (*)(const void* passData, void* executeFn, const RgPassContext& ctx) noexcept;

    struct TextureResourceNode {
        const char*      name          = nullptr;
        RhiTextureDesc   desc{};
        RhiTextureHandle physicalHandle{};
        IRhiSwapchain*   swapchain     = nullptr;
        u32              swapchainImageIndex = 0U;
        RhiTextureLayout initialLayout = RhiTextureLayout::Undefined;
        RhiTextureLayout finalLayout   = RhiTextureLayout::Undefined;
        bool             imported      = false;
        bool             isSwapchain   = false;
        u32              firstExecPass = kRgMaxPasses;
        u32              lastExecPass  = 0U;
        bool             usedByLivePass = false;
    };

    struct BufferResourceNode {
        const char*           name           = nullptr;
        RhiBufferDesc         desc{};
        RhiBufferHandle       physicalHandle{};
        RhiPipelineStageFlags initialStage   = RhiPipelineStageFlags::None;
        RhiAccessFlags        initialAccess  = RhiAccessFlags::None;
        bool                  imported       = false;
        u32                   firstExecPass  = kRgMaxPasses;
        u32                   lastExecPass   = 0U;
        bool                  usedByLivePass = false;
    };

    struct TextureAccess {
        u32                        resourceIndex = 0U;
        RgTextureUsage             usage         = RgTextureUsage::SampledFragment;
        RhiTextureSubresourceRange subresource{};
        RhiLoadOp                  requestedLoadOp = RhiLoadOp::Clear;
        RhiLoadOp                  resolvedLoadOp  = RhiLoadOp::Clear;
        RhiStoreOp                 resolvedStoreOp = RhiStoreOp::Store;
        RhiClearColor              clearColor{};
        f32                        clearDepth    = 1.0f;
        bool                       isWrite       = false;
    };

    struct BufferAccess {
        u32           resourceIndex = 0U;
        RgBufferUsage usage         = RgBufferUsage::UniformGraphics;
        bool          isWrite       = false;
    };

    struct PassNode {
        const char*    name       = nullptr;
        RgPassType     type       = RgPassType::Graphics;
        bool           sideEffect = false;
        bool           alive      = false;
        u32            execOrder  = 0U;

        const void*    passData   = nullptr;
        void*          executeFn  = nullptr;
        ExecuteThunkFn executeThunk = nullptr;

        std::array<TextureAccess, kMaxAccessesPerPass> textureAccesses{};
        u32                                            textureAccessCount = 0U;
        std::array<BufferAccess, kMaxAccessesPerPass>  bufferAccesses{};
        u32                                            bufferAccessCount = 0U;

        u32  colorAttachmentCount = 0U;
        bool hasDepthAttachment   = false;
        bool usesSwapchain        = false;

        // Arena-backed slices of synthesized barriers to execute before this pass.
        RhiBufferBarrier*  bufferBarriers       = nullptr;
        u32                bufferBarrierCount   = 0U;
        RhiTextureBarrier* textureBarriers      = nullptr;
        u32                textureBarrierCount  = 0U;
    };

    struct RecordedFrameTimings {
        u32                                  passCount = 0U;
        std::array<const char*, kRgMaxPasses> passNames{};
    };

    bool BeginPassRegistration(const char* name, RgPassType type, u32& outPassIndex) noexcept;
    void CancelPassRegistration(u32 passIndex) noexcept;
    void CommitPassRegistration(u32 passIndex,
                                const void* passData,
                                void* executeFn,
                                ExecuteThunkFn thunk) noexcept;

    bool ValidateTextureHandle(RgTextureHandle handle) const noexcept;
    bool ValidateBufferHandle(RgBufferHandle handle) const noexcept;

    RhiTextureHandle      ResolveTexture(RgTextureHandle handle) const noexcept;
    RhiBufferHandle       ResolveBuffer(RgBufferHandle handle) const noexcept;
    const RhiTextureDesc* ResolveTextureDesc(RgTextureHandle handle) const noexcept;
    const RhiBufferDesc*  ResolveBufferDesc(RgBufferHandle handle) const noexcept;

    IRhiDevice&           m_device;
    LinearAllocator       m_arena;
    TransientResourcePool m_pool;

    u32  m_generation = 1U;
    bool m_compiled   = false;

    std::array<TextureResourceNode, kRgMaxResources> m_textures{};
    u32                                              m_textureCount = 0U;

    std::array<BufferResourceNode, kRgMaxResources>  m_buffers{};
    u32                                              m_bufferCount = 0U;

    std::array<PassNode, kRgMaxPasses>               m_passes{};
    u32                                              m_passCount = 0U;

    std::array<u32, kRgMaxPasses>                    m_executionOrder{};
    u32                                              m_executedPassCount = 0U;

    RhiTextureBarrier* m_epilogueTextureBarriers     = nullptr;
    u32                m_epilogueTextureBarrierCount = 0U;

    RgCompiledStats                                  m_stats{};
    std::array<RgCompiledPassInfo, kRgMaxPasses>     m_compiledPasses{};
    u32                                              m_compiledPassCount = 0U;

    bool                                                     m_timestampsEnabled = false;
    std::array<RhiQueryPoolHandle, kRgMaxFramesInFlight>     m_timestampPools{};
    std::array<RecordedFrameTimings, kRgMaxFramesInFlight>   m_recordedTimings{};
};

} // namespace ixion
