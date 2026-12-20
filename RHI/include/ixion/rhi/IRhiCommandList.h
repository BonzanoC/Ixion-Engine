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
    virtual void DrawMeshTasks(u32 groupCountX, u32 groupCountY = 1, u32 groupCountZ = 1) noexcept = 0;

    virtual void DrawIndexedIndirect(RhiBufferHandle indirectBuffer,
                                     usize offsetBytes,
                                     u32 drawCount,
                                     u32 strideBytes = static_cast<u32>(sizeof(RhiDrawIndexedIndirectCommand))) noexcept = 0;
    virtual void DrawIndexedIndirectCount(RhiBufferHandle indirectBuffer,
                                          usize offsetBytes,
                                          RhiBufferHandle countBuffer,
                                          usize countBufferOffsetBytes,
                                          u32 maxDrawCount,
                                          u32 strideBytes = static_cast<u32>(sizeof(RhiDrawIndexedIndirectCommand))) noexcept = 0;
    virtual void DrawMeshTasksIndirect(RhiBufferHandle indirectBuffer,
                                       usize offsetBytes,
                                       u32 drawCount,
                                       u32 strideBytes = static_cast<u32>(sizeof(RhiDrawMeshTasksIndirectCommand))) noexcept = 0;
    virtual void DrawMeshTasksIndirectCount(RhiBufferHandle indirectBuffer,
                                            usize offsetBytes,
                                            RhiBufferHandle countBuffer,
                                            usize countBufferOffsetBytes,
                                            u32 maxDrawCount,
                                            u32 strideBytes = static_cast<u32>(sizeof(RhiDrawMeshTasksIndirectCommand))) noexcept = 0;

    virtual void SetDepthBias(f32 constantFactor, f32 clamp, f32 slopeFactor) noexcept = 0;

    virtual bool BindComputePipeline(RhiPipelineHandle pipeline) noexcept = 0;
    virtual bool BindComputeDescriptorSet(u32 setIndex,
                                          RhiPipelineHandle pipeline,
                                          RhiDescriptorSetHandle set) noexcept = 0;
    virtual bool Dispatch(u32 groupCountX, u32 groupCountY = 1, u32 groupCountZ = 1) noexcept = 0;

    virtual bool BufferBarrier(std::span<const RhiBufferBarrier> barriers) noexcept = 0;
    virtual bool TextureBarrier(std::span<const RhiTextureBarrier> barriers) noexcept = 0;

    virtual bool FillBuffer(RhiBufferHandle buffer, usize offsetBytes, usize sizeBytes, u32 value) noexcept = 0;
    virtual bool CopyBuffer(RhiBufferHandle src,
                            usize srcOffset,
                            RhiBufferHandle dst,
                            usize dstOffset,
                            usize sizeBytes) noexcept = 0;

    virtual bool ResetQueryPool(RhiQueryPoolHandle pool, u32 firstQuery, u32 queryCount) noexcept = 0;
    virtual bool WriteTimestamp(RhiQueryPoolHandle pool,
                                u32 queryIndex,
                                RhiPipelineStageFlags stage) noexcept = 0;

    virtual void BeginDebugLabel(const char* name,
                                 f32 r = 0.2f,
                                 f32 g = 0.6f,
                                 f32 b = 1.0f,
                                 f32 a = 1.0f) noexcept = 0;
    virtual void EndDebugLabel() noexcept = 0;
};

} // namespace ixion