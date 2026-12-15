#pragma once

#include "ixion/core/Capabilities.h"
#include "ixion/rhi/IRhiCommandList.h"
#include "ixion/rhi/IRhiSwapchain.h"
#include "ixion/rhi/RhiTypes.h"

#include <memory>

namespace ixion {

class IRhiDevice {
public:
    virtual ~IRhiDevice() = default;

    virtual RhiBackend       GetBackend() const noexcept = 0;
    virtual GpuCapabilities  GetGpuCapabilities() const noexcept = 0;
    virtual RhiResourceStats GetResourceStats() const noexcept = 0;

    virtual std::unique_ptr<IRhiSwapchain> CreateSwapchain(const RhiSwapchainDesc& desc) noexcept = 0;

    virtual RhiBufferHandle   CreateBuffer(const RhiBufferDesc& desc) noexcept = 0;
    virtual void              DestroyBuffer(RhiBufferHandle handle) noexcept = 0;
    virtual bool              UploadBufferData(RhiBufferHandle handle,
                                               const void* data,
                                               usize sizeBytes,
                                               usize offsetBytes = 0) noexcept = 0;

    virtual RhiTextureHandle  CreateTexture(const RhiTextureDesc& desc) noexcept = 0;
    virtual void              DestroyTexture(RhiTextureHandle handle) noexcept = 0;

    virtual RhiShaderHandle   CreateShader(const RhiShaderDesc& desc) noexcept = 0;
    virtual void              DestroyShader(RhiShaderHandle handle) noexcept = 0;

    virtual RhiPipelineHandle CreateGraphicsPipeline(const RhiGraphicsPipelineDesc& desc) noexcept = 0;
    virtual void              DestroyPipeline(RhiPipelineHandle handle) noexcept = 0;

    virtual IRhiCommandList*  BeginCommandList() noexcept = 0;
    virtual bool              SubmitCommandList(IRhiCommandList* cmdList,
                                                IRhiSwapchain* swapchain = nullptr,
                                                u32 swapchainImageIndex = 0) noexcept = 0;
    virtual void              WaitIdle() noexcept = 0;
};

std::unique_ptr<IRhiDevice> CreateRhiDevice(const RhiDeviceDesc& desc) noexcept;

} // namespace ixion