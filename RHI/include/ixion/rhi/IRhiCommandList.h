#pragma once

#include "ixion/rhi/RhiTypes.h"

namespace ixion {

class IRhiCommandList {
public:
    virtual ~IRhiCommandList() = default;

    virtual bool Begin() noexcept = 0;
    virtual bool End() noexcept = 0;

    virtual void BeginRenderPass(const RhiRenderPassBeginDesc& desc) noexcept = 0;
    virtual void EndRenderPass() noexcept = 0;

    virtual void SetViewport(const RhiViewport& viewport) noexcept = 0;
    virtual void SetScissor(const RhiRect2D& scissor) noexcept = 0;

    virtual void BindPipeline(RhiPipelineHandle pipeline) noexcept = 0;
    virtual bool BindDescriptorSet(u32 setIndex,
                                   RhiPipelineHandle pipeline,
                                   RhiDescriptorSetHandle set) noexcept = 0;
    virtual bool PushConstants(RhiPipelineHandle pipeline,
                               RhiShaderStageFlags stages,
                               u32 offset,
                               u32 size,
                               const void* data) noexcept = 0;
    virtual void BindVertexBuffer(u32 binding, RhiBufferHandle buffer, usize offsetBytes = 0) noexcept = 0;
    virtual void BindIndexBuffer(RhiBufferHandle buffer, usize offsetBytes = 0, bool useU16 = false) noexcept = 0;

    virtual void Draw(u32 vertexCount, u32 instanceCount = 1, u32 firstVertex = 0, u32 firstInstance = 0) noexcept = 0;
    virtual void DrawIndexed(u32 indexCount,
                             u32 instanceCount = 1,
                             u32 firstIndex = 0,
                             i32 vertexOffset = 0,
                             u32 firstInstance = 0) noexcept = 0;
};

} // namespace ixion