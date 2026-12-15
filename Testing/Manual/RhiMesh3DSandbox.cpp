#include "ixion/core/Capabilities.h"
#include "ixion/core/Log.h"
#include "ixion/core/MathUtils.h"
#include "ixion/engine/AssetLoader.h"
#include "ixion/engine/Camera.h"
#include "ixion/engine/Material.h"
#include "ixion/engine/MeshComponent.h"
#include "ixion/engine/MeshData.h"
#include "ixion/engine/Scene.h"
#include "ixion/platform/Window.h"
#include "ixion/rhi/IRhiDevice.h"
#include "ixion/tools/ShaderCompiler.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

using namespace ixion;
using namespace ixion::tools;

namespace {

struct SandboxOptions {
    std::string modelPath{};
    std::string textureOverridePath{};
    bool        startLambert = false;
    bool        startFreeFly = false;
    u64         maxFrames    = 0; // 0 == unlimited
};

struct GpuMesh {
    RhiBufferHandle vertexBuffer{};
    RhiBufferHandle indexBuffer{};
    u32             indexCount = 0;
    AABB            localBounds{};
};

struct GpuMaterial {
    MaterialData           data{};
    MaterialFlags          boundTextureFlags = MaterialFlags::None;
    RhiBufferHandle        ubo{};
    RhiDescriptorSetHandle descriptorSet{};
};

SandboxOptions ParseArgs(int argc, char** argv) noexcept {
    SandboxOptions opts{};
    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        if (std::strncmp(arg, "--model=", 8) == 0) {
            opts.modelPath = arg + 8;
        } else if (std::strncmp(arg, "--texture=", 10) == 0) {
            opts.textureOverridePath = arg + 10;
        } else if (std::strcmp(arg, "--lambert") == 0) {
            opts.startLambert = true;
        } else if (std::strcmp(arg, "--freefly") == 0) {
            opts.startFreeFly = true;
        } else if (std::strncmp(arg, "--max-frames=", 13) == 0) {
            const long long val = std::strtoll(arg + 13, nullptr, 10);
            if (val > 0) {
                opts.maxFrames = static_cast<u64>(val);
            }
        }
    }
    return opts;
}

RhiTextureHandle CreateTextureFromImage(IRhiDevice& device,
                                        const ImageData& image,
                                        RhiFormat format,
                                        const char* debugName,
                                        std::vector<RhiTextureHandle>& ownedTextures) noexcept {
    if (!image.IsValid()) {
        return {};
    }
    const RhiTextureHandle handle = device.CreateTexture(RhiTextureDesc{
        image.width,
        image.height,
        1,
        format,
        RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst,
        debugName
    });
    if (!handle.IsValid()) {
        return {};
    }
    if (!device.UploadTextureData(handle, image.pixels.data(), image.pixels.size(), image.width, image.height, format)) {
        device.DestroyTexture(handle);
        return {};
    }
    ownedTextures.push_back(handle);
    return handle;
}

bool UploadGpuMesh(IRhiDevice& device, const MeshData& mesh, const char* debugPrefix, GpuMesh& outGpu) noexcept {
    if (!mesh.IsValid()) {
        return false;
    }
    const usize vbBytes = mesh.vertices.size() * sizeof(Vertex3D);
    const usize ibBytes = mesh.indices.size() * sizeof(u32);

    outGpu.vertexBuffer = device.CreateBuffer(RhiBufferDesc{
        vbBytes,
        RhiBufferUsage::Vertex | RhiBufferUsage::TransferDst,
        RhiMemoryUsage::GpuOnly,
        debugPrefix
    });
    outGpu.indexBuffer = device.CreateBuffer(RhiBufferDesc{
        ibBytes,
        RhiBufferUsage::Index | RhiBufferUsage::TransferDst,
        RhiMemoryUsage::GpuOnly,
        debugPrefix
    });
    if (!outGpu.vertexBuffer.IsValid() || !outGpu.indexBuffer.IsValid()) {
        return false;
    }
    if (!device.UploadBufferData(outGpu.vertexBuffer, mesh.vertices.data(), vbBytes, 0) ||
        !device.UploadBufferData(outGpu.indexBuffer, mesh.indices.data(), ibBytes, 0)) {
        return false;
    }
    outGpu.indexCount  = static_cast<u32>(mesh.indices.size());
    outGpu.localBounds = mesh.localBounds;
    return true;
}

bool WriteMaterialDescriptorSet(IRhiDevice& device,
                                RhiDescriptorSetHandle set,
                                RhiBufferHandle ubo,
                                RhiTextureHandle baseColorTex,
                                RhiTextureHandle normalTex,
                                RhiTextureHandle mrTex,
                                RhiTextureHandle emissiveTex,
                                RhiSamplerHandle sampler) noexcept {
    RhiDescriptorWrite wUbo{};
    wUbo.set          = set;
    wUbo.binding      = 0;
    wUbo.type         = RhiDescriptorType::UniformBuffer;
    wUbo.buffer       = ubo;
    wUbo.bufferOffset = 0;
    wUbo.bufferRange  = sizeof(MaterialUniformData);
    if (!device.UpdateDescriptorSet(wUbo)) {
        return false;
    }

    const std::array<RhiTextureHandle, 4> maps{baseColorTex, normalTex, mrTex, emissiveTex};
    for (u32 i = 0; i < 4U; ++i) {
        RhiDescriptorWrite wMap{};
        wMap.set     = set;
        wMap.binding = i + 1U;
        wMap.type    = RhiDescriptorType::CombinedImageSampler;
        wMap.texture = maps[i];
        wMap.sampler = sampler;
        if (!device.UpdateDescriptorSet(wMap)) {
            return false;
        }
    }
    return true;
}

} // namespace

int main(int argc, char** argv) {
    const SandboxOptions opts = ParseArgs(argc, argv);

    IX_LOG_INFO("Mesh3DSandbox", "Starting Ixion 3D PBR Mesh Sandbox (100%% Ixion::RHI, zero raw vk* calls)...");
    IX_LOG_INFO("Mesh3DSandbox", "Controls: RMB+Drag=Look | WASD/Space/Ctrl=Move | Shift=Sprint | Up/Down=Zoom | Enter=PBR/Lambert | Left/Right=Orbit/FreeFly | ESC=Exit");

    WindowDesc winDesc{};
    winDesc.title     = "Ixion Engine - 3D PBR Mesh Sandbox (Enter: PBR/Lambert, Left/Right: Orbit/FreeFly, ESC: Exit)";
    winDesc.width     = 1280;
    winDesc.height    = 720;
    winDesc.resizable = true;
    winDesc.headless  = false;

    auto window = CreatePlatformWindow(winDesc);
    if (!window) {
        IX_LOG_ERROR("Mesh3DSandbox", "Failed to create platform window.");
        return 1;
    }

    RhiDeviceDesc devDesc{};
    devDesc.preferredBackend  = RhiBackend::Vulkan;
    devDesc.appName           = "Ixion RHI 3D PBR Mesh Sandbox";
    devDesc.enableValidation  = true;
    devDesc.preferDiscreteGpu = true;

    auto device = CreateRhiDevice(devDesc);
    if (!device) {
        IX_LOG_ERROR("Mesh3DSandbox", "Failed to create RHI Vulkan device.");
        return 1;
    }

    HardwareCapabilities hw = ProbeHardwareCapabilities();
    hw.gpu                  = device->GetGpuCapabilities();
    const TierPolicy policy = ResolveTierPolicy(hw, TierConfigOverride{});
    LogCapabilitiesSummary(hw, policy);

    RhiSwapchainDesc scDesc{};
    scDesc.windowHandle         = window->GetNativeHandle();
    scDesc.width                = window->GetWidth();
    scDesc.height               = window->GetHeight();
    scDesc.presentMode          = RhiPresentMode::Mailbox;
    scDesc.preferredFormat      = RhiFormat::BGRA8_SRGB;
    scDesc.enableDepth          = true;
    scDesc.preferredDepthFormat = RhiFormat::D32_FLOAT;

    auto swapchain = device->CreateSwapchain(scDesc);
    if (!swapchain || !swapchain->HasDepthBuffer()) {
        IX_LOG_ERROR("Mesh3DSandbox", "Failed to create depth-enabled RHI swapchain.");
        return 1;
    }

    // Track GPU resources for guaranteed zero-leak teardown
    RhiShaderHandle              vs{};
    RhiShaderHandle              fs{};
    RhiDescriptorSetLayoutHandle set0Layout{};
    RhiDescriptorSetLayoutHandle set1Layout{};
    RhiPipelineHandle            opaquePipeline{};
    RhiPipelineHandle            doubleSidedPipeline{};
    RhiSamplerHandle             sampler{};
    std::vector<RhiTextureHandle>       ownedTextures{};
    std::vector<RhiBufferHandle>        sceneUbos{};
    std::vector<RhiDescriptorSetHandle> sceneSets{};
    std::array<GpuMaterial, 2>          materials{};
    GpuMesh                             primaryGpuMesh{};
    GpuMesh                             satelliteGpuMesh{};

    const auto cleanupAll = [&]() {
        device->WaitIdle();
        device->DestroyBuffer(satelliteGpuMesh.indexBuffer);
        device->DestroyBuffer(satelliteGpuMesh.vertexBuffer);
        device->DestroyBuffer(primaryGpuMesh.indexBuffer);
        device->DestroyBuffer(primaryGpuMesh.vertexBuffer);
        for (auto& mat : materials) {
            device->DestroyDescriptorSet(mat.descriptorSet);
            device->DestroyBuffer(mat.ubo);
        }
        for (usize i = 0; i < sceneSets.size(); ++i) {
            device->DestroyDescriptorSet(sceneSets[i]);
        }
        for (usize i = 0; i < sceneUbos.size(); ++i) {
            device->DestroyBuffer(sceneUbos[i]);
        }
        device->DestroySampler(sampler);
        for (const RhiTextureHandle tex : ownedTextures) {
            device->DestroyTexture(tex);
        }
        device->DestroyPipeline(doubleSidedPipeline);
        device->DestroyPipeline(opaquePipeline);
        device->DestroyDescriptorSetLayout(set1Layout);
        device->DestroyDescriptorSetLayout(set0Layout);
        device->DestroyShader(fs);
        device->DestroyShader(vs);
    };

    // 1. Compile GLSL -> SPIR-V via Ixion::ShaderCompiler
    const std::filesystem::path shaderDir(IXION_SHADER_SOURCE_DIR);
    ShaderCompileOptions compileOpts{};
    const ShaderCompileResult vertRes = ShaderCompiler::CompileGlslFileToSpirv(
        shaderDir / "pbr_mesh.vert", ShaderStage::Vertex, compileOpts);
    const ShaderCompileResult fragRes = ShaderCompiler::CompileGlslFileToSpirv(
        shaderDir / "pbr_mesh.frag", ShaderStage::Fragment, compileOpts);
    if (!vertRes.success || !fragRes.success) {
        IX_LOG_ERROR("Mesh3DSandbox", "Shader compilation failed.\nVS: %s\nFS: %s",
                     vertRes.errorMessage.c_str(), fragRes.errorMessage.c_str());
        return 1;
    }

    vs = device->CreateShader(RhiShaderDesc{RhiShaderStage::Vertex, vertRes.spirv, "main", "PbrMeshVS"});
    fs = device->CreateShader(RhiShaderDesc{RhiShaderStage::Fragment, fragRes.spirv, "main", "PbrMeshFS"});
    if (!vs.IsValid() || !fs.IsValid()) {
        IX_LOG_ERROR("Mesh3DSandbox", "Failed to create RHI shaders.");
        cleanupAll();
        return 1;
    }

    // 2. Descriptor Set Layouts (Set 0 = SceneUBO, Set 1 = MaterialUBO + 4 maps)
    RhiDescriptorSetLayoutDesc set0Desc{};
    set0Desc.bindingCount = 1;
    set0Desc.bindings[0]  = RhiDescriptorBinding{
        0, RhiDescriptorType::UniformBuffer, 1,
        RhiShaderStageFlags::Vertex | RhiShaderStageFlags::Fragment
    };
    set0Desc.debugName = "SceneSet0Layout";
    set0Layout = device->CreateDescriptorSetLayout(set0Desc);

    RhiDescriptorSetLayoutDesc set1Desc{};
    set1Desc.bindingCount = 5;
    set1Desc.bindings[0]  = RhiDescriptorBinding{0, RhiDescriptorType::UniformBuffer, 1, RhiShaderStageFlags::Fragment};
    set1Desc.bindings[1]  = RhiDescriptorBinding{1, RhiDescriptorType::CombinedImageSampler, 1, RhiShaderStageFlags::Fragment};
    set1Desc.bindings[2]  = RhiDescriptorBinding{2, RhiDescriptorType::CombinedImageSampler, 1, RhiShaderStageFlags::Fragment};
    set1Desc.bindings[3]  = RhiDescriptorBinding{3, RhiDescriptorType::CombinedImageSampler, 1, RhiShaderStageFlags::Fragment};
    set1Desc.bindings[4]  = RhiDescriptorBinding{4, RhiDescriptorType::CombinedImageSampler, 1, RhiShaderStageFlags::Fragment};
    set1Desc.debugName    = "MaterialSet1Layout";
    set1Layout = device->CreateDescriptorSetLayout(set1Desc);

    if (!set0Layout.IsValid() || !set1Layout.IsValid()) {
        IX_LOG_ERROR("Mesh3DSandbox", "Failed to create descriptor set layouts.");
        cleanupAll();
        return 1;
    }

    // 3. Load primary mesh + material (or clean procedural cube + checkerboard fallback)
    MeshData     primaryMeshData{};
    MaterialData primaryMatData{};
    bool         loadedFromGltf = false;

    if (!opts.modelPath.empty()) {
        std::string loadErr{};
        if (LoadGltfMeshFromFile(opts.modelPath, primaryMeshData, &loadErr, &primaryMatData)) {
            loadedFromGltf = true;
            IX_LOG_INFO("Mesh3DSandbox", "Loaded glTF mesh '%s' (%zu verts, %zu indices, material='%s').",
                        primaryMeshData.name.c_str(),
                        primaryMeshData.vertices.size(),
                        primaryMeshData.indices.size(),
                        primaryMatData.name.c_str());
        } else {
            IX_LOG_WARN("Mesh3DSandbox", "Failed to load glTF '%s' (%s); falling back to UnitCube + checkerboard.",
                        opts.modelPath.c_str(), loadErr.c_str());
        }
    }

    if (!loadedFromGltf) {
        primaryMeshData                = CreateUnitCubeMesh();
        primaryMatData                 = MaterialData{};
        primaryMatData.name            = "FallbackCheckerDielectric";
        primaryMatData.baseColorFactor = Vec4{1.0f, 1.0f, 1.0f, 1.0f};
        primaryMatData.metallicFactor  = 0.0f;
        primaryMatData.roughnessFactor = 0.45f;
    }
    primaryMatData.debugLambert = opts.startLambert;

    const MeshData satelliteMeshData = CreateUnitCubeMesh();

    // 4. Graphics pipelines (CCW + Back-face culling, optional DoubleSided pipeline if needed)
    const std::array<RhiVertexBinding, 1> vBindings{{{0, static_cast<u32>(sizeof(Vertex3D)), false}}};
    const std::array<RhiVertexAttribute, 4> vAttrs{{
        {0, 0, RhiFormat::R32G32B32_FLOAT, static_cast<u32>(offsetof(Vertex3D, position))},
        {1, 0, RhiFormat::R32G32B32_FLOAT, static_cast<u32>(offsetof(Vertex3D, normal))},
        {2, 0, RhiFormat::R32G32_FLOAT, static_cast<u32>(offsetof(Vertex3D, uv))},
        {3, 0, RhiFormat::R32G32B32A32_FLOAT, static_cast<u32>(offsetof(Vertex3D, tangent))}
    }};
    const std::array<RhiDescriptorSetLayoutHandle, 2> pipeLayouts{set0Layout, set1Layout};
    const std::array<RhiPushConstantRange, 1> pushRanges{{
        {RhiShaderStageFlags::Vertex, 0, static_cast<u32>(sizeof(ObjectPushConstants))}
    }};

    RhiGraphicsPipelineDesc pipeDesc{};
    pipeDesc.vertexShader         = vs;
    pipeDesc.fragmentShader       = fs;
    pipeDesc.vertexBindings       = vBindings;
    pipeDesc.vertexAttributes     = vAttrs;
    pipeDesc.descriptorSetLayouts = pipeLayouts;
    pipeDesc.pushConstantRanges   = pushRanges;
    pipeDesc.topology             = RhiPrimitiveTopology::TriangleList;
    pipeDesc.cullMode             = RhiCullMode::Back;
    pipeDesc.frontFace            = RhiFrontFace::CounterClockwise;
    pipeDesc.colorFormat          = swapchain->GetFormat();
    pipeDesc.depthFormat          = swapchain->GetDepthFormat();
    pipeDesc.depthTestEnable      = true;
    pipeDesc.depthWriteEnable     = true;
    pipeDesc.debugName            = "PbrOpaquePipeline";

    opaquePipeline = device->CreateGraphicsPipeline(pipeDesc);
    if (!opaquePipeline.IsValid()) {
        IX_LOG_ERROR("Mesh3DSandbox", "Failed to create opaque PBR pipeline.");
        cleanupAll();
        return 1;
    }

    if (primaryMatData.doubleSided) {
        RhiGraphicsPipelineDesc dsDesc = pipeDesc;
        dsDesc.cullMode                = RhiCullMode::None;
        dsDesc.debugName               = "PbrDoubleSidedPipeline";
        doubleSidedPipeline            = device->CreateGraphicsPipeline(dsDesc);
        if (!doubleSidedPipeline.IsValid()) {
            IX_LOG_ERROR("Mesh3DSandbox", "Failed to create double-sided PBR pipeline.");
            cleanupAll();
            return 1;
        }
    }

    // 5. Fallback 1x1 textures, checkerboard, and anisotropic sampler
    const RhiTextureHandle fallbackWhiteSrgb = CreateTextureFromImage(
        *device, CreateDefaultWhiteImage(), RhiFormat::RGBA8_SRGB, "FallbackWhiteSRGB", ownedTextures);
    const RhiTextureHandle fallbackNormalUnorm = CreateTextureFromImage(
        *device, CreateDefaultFlatNormalImage(), RhiFormat::RGBA8_UNORM, "FallbackNormalUNORM", ownedTextures);
    const RhiTextureHandle fallbackMrUnorm = CreateTextureFromImage(
        *device, CreateDefaultMetallicRoughnessImage(), RhiFormat::RGBA8_UNORM, "FallbackMrUNORM", ownedTextures);
    const RhiTextureHandle fallbackBlackSrgb = CreateTextureFromImage(
        *device, CreateSolidColorImage(0, 0, 0, 255), RhiFormat::RGBA8_SRGB, "FallbackBlackSRGB", ownedTextures);

    RhiSamplerDesc samplerDesc{};
    samplerDesc.minFilter     = RhiFilterMode::Linear;
    samplerDesc.magFilter     = RhiFilterMode::Linear;
    samplerDesc.addressU      = RhiAddressMode::Repeat;
    samplerDesc.addressV      = RhiAddressMode::Repeat;
    samplerDesc.addressW      = RhiAddressMode::Repeat;
    samplerDesc.maxAnisotropy = 16.0f;
    samplerDesc.debugName     = "PbrAnisoSampler";
    sampler = device->CreateSampler(samplerDesc);

    if (!fallbackWhiteSrgb.IsValid() || !fallbackNormalUnorm.IsValid() ||
        !fallbackMrUnorm.IsValid() || !fallbackBlackSrgb.IsValid() || !sampler.IsValid()) {
        IX_LOG_ERROR("Mesh3DSandbox", "Failed to create fallback textures or sampler.");
        cleanupAll();
        return 1;
    }

    // Helper to load optional image file with clean fallback warning
    const auto loadOptionalTexture = [&](const std::string& path,
                                         RhiFormat fmt,
                                         RhiTextureHandle fallback,
                                         MaterialFlags flagBit,
                                         MaterialFlags& ioFlags,
                                         const char* slotName) -> RhiTextureHandle {
        if (path.empty()) {
            return fallback;
        }
        ImageData   img{};
        std::string err{};
        if (!LoadImageFromFile(path, img, &err)) {
            IX_LOG_WARN("Mesh3DSandbox", "Could not load %s texture '%s' (%s); using fallback.",
                        slotName, path.c_str(), err.c_str());
            return fallback;
        }
        const RhiTextureHandle tex = CreateTextureFromImage(*device, img, fmt, slotName, ownedTextures);
        if (!tex.IsValid()) {
            IX_LOG_WARN("Mesh3DSandbox", "GPU upload failed for %s texture '%s'; using fallback.",
                        slotName, path.c_str());
            return fallback;
        }
        ioFlags = ioFlags | flagBit;
        return tex;
    };

    // Material 0 (Primary: glTF or fallback checkerboard dielectric)
    materials[0].data = primaryMatData;
    RhiTextureHandle mat0BaseColor = fallbackWhiteSrgb;
    if (!opts.textureOverridePath.empty()) {
        mat0BaseColor = loadOptionalTexture(opts.textureOverridePath,
                                            RhiFormat::RGBA8_SRGB,
                                            fallbackWhiteSrgb,
                                            MaterialFlags::HasBaseColorMap,
                                            materials[0].boundTextureFlags,
                                            "OverrideBaseColor");
    } else if (!primaryMatData.baseColorTexturePath.empty()) {
        mat0BaseColor = loadOptionalTexture(primaryMatData.baseColorTexturePath,
                                            RhiFormat::RGBA8_SRGB,
                                            fallbackWhiteSrgb,
                                            MaterialFlags::HasBaseColorMap,
                                            materials[0].boundTextureFlags,
                                            "GltfBaseColor");
    } else if (!loadedFromGltf) {
        const ImageData checker = CreateCheckerboardImage(256, 256, 32);
        const RhiTextureHandle checkerTex = CreateTextureFromImage(
            *device, checker, RhiFormat::RGBA8_SRGB, "CheckerboardBaseColor", ownedTextures);
        if (checkerTex.IsValid()) {
            mat0BaseColor                  = checkerTex;
            materials[0].boundTextureFlags = materials[0].boundTextureFlags | MaterialFlags::HasBaseColorMap;
        }
    }

    const RhiTextureHandle mat0Normal = loadOptionalTexture(primaryMatData.normalTexturePath,
                                                            RhiFormat::RGBA8_UNORM,
                                                            fallbackNormalUnorm,
                                                            MaterialFlags::HasNormalMap,
                                                            materials[0].boundTextureFlags,
                                                            "GltfNormal");
    const RhiTextureHandle mat0Mr = loadOptionalTexture(primaryMatData.metallicRoughnessTexturePath,
                                                        RhiFormat::RGBA8_UNORM,
                                                        fallbackMrUnorm,
                                                        MaterialFlags::HasMetallicRoughnessMap,
                                                        materials[0].boundTextureFlags,
                                                        "GltfMetallicRoughness");
    const RhiTextureHandle mat0Emissive = loadOptionalTexture(primaryMatData.emissiveTexturePath,
                                                              RhiFormat::RGBA8_SRGB,
                                                              fallbackBlackSrgb,
                                                              MaterialFlags::HasEmissiveMap,
                                                              materials[0].boundTextureFlags,
                                                              "GltfEmissive");

    // Material 1 (Satellite: polished industrial metallic gold/copper)
    materials[1].data                 = MaterialData{};
    materials[1].data.name            = "IndustrialMetallicSatellite";
    materials[1].data.baseColorFactor = Vec4{0.95f, 0.72f, 0.25f, 1.0f};
    materials[1].data.metallicFactor  = 0.90f;
    materials[1].data.roughnessFactor = 0.22f;
    materials[1].data.debugLambert    = opts.startLambert;
    materials[1].boundTextureFlags    = MaterialFlags::None;

    const auto uploadAllMaterials = [&]() -> bool {
        for (auto& mat : materials) {
            const MaterialUniformData packed = PackMaterialUniform(mat.data, mat.boundTextureFlags);
            if (!device->UploadBufferData(mat.ubo, &packed, sizeof(packed), 0)) {
                return false;
            }
        }
        return true;
    };

    for (usize i = 0; i < materials.size(); ++i) {
        materials[i].ubo = device->CreateBuffer(RhiBufferDesc{
            sizeof(MaterialUniformData), RhiBufferUsage::Uniform, RhiMemoryUsage::CpuToGpu, "MaterialUBO"
        });
        materials[i].descriptorSet = device->CreateDescriptorSet(set1Layout);
        if (!materials[i].ubo.IsValid() || !materials[i].descriptorSet.IsValid()) {
            IX_LOG_ERROR("Mesh3DSandbox", "Failed to create material %zu GPU resources.", i);
            cleanupAll();
            return 1;
        }
    }

    if (!WriteMaterialDescriptorSet(*device,
                                    materials[0].descriptorSet,
                                    materials[0].ubo,
                                    mat0BaseColor,
                                    mat0Normal,
                                    mat0Mr,
                                    mat0Emissive,
                                    sampler) ||
        !WriteMaterialDescriptorSet(*device,
                                    materials[1].descriptorSet,
                                    materials[1].ubo,
                                    fallbackWhiteSrgb,
                                    fallbackNormalUnorm,
                                    fallbackMrUnorm,
                                    fallbackBlackSrgb,
                                    sampler) ||
        !uploadAllMaterials()) {
        IX_LOG_ERROR("Mesh3DSandbox", "Failed to update or upload material descriptor sets.");
        cleanupAll();
        return 1;
    }

    // 6. Per-frame-in-flight Scene UBOs & Set 0 descriptors
    const u32 maxFramesInFlight = swapchain->GetMaxFramesInFlight();
    sceneUbos.resize(maxFramesInFlight);
    sceneSets.resize(maxFramesInFlight);
    for (u32 f = 0; f < maxFramesInFlight; ++f) {
        sceneUbos[f] = device->CreateBuffer(RhiBufferDesc{
            sizeof(SceneUniformData), RhiBufferUsage::Uniform, RhiMemoryUsage::CpuToGpu, "SceneUBO"
        });
        sceneSets[f] = device->CreateDescriptorSet(set0Layout);
        if (!sceneUbos[f].IsValid() || !sceneSets[f].IsValid()) {
            IX_LOG_ERROR("Mesh3DSandbox", "Failed to create per-frame scene UBO/descriptor set.");
            cleanupAll();
            return 1;
        }
        RhiDescriptorWrite wScene{};
        wScene.set          = sceneSets[f];
        wScene.binding      = 0;
        wScene.type         = RhiDescriptorType::UniformBuffer;
        wScene.buffer       = sceneUbos[f];
        wScene.bufferOffset = 0;
        wScene.bufferRange  = sizeof(SceneUniformData);
        if (!device->UpdateDescriptorSet(wScene)) {
            IX_LOG_ERROR("Mesh3DSandbox", "Failed to update per-frame scene descriptor set.");
            cleanupAll();
            return 1;
        }
    }

    // 7. Upload primary and satellite GPU meshes
    if (!UploadGpuMesh(*device, primaryMeshData, "PrimaryMesh", primaryGpuMesh) ||
        !UploadGpuMesh(*device, satelliteMeshData, "SatelliteMesh", satelliteGpuMesh)) {
        IX_LOG_ERROR("Mesh3DSandbox", "Failed to upload GPU meshes.");
        cleanupAll();
        return 1;
    }

    // 8. Build hierarchical ECS Scene (Camera + Primary Parent + Satellite Child)
    Scene scene{};
    auto& registry = scene.GetRegistry();

    const Entity camEntity = scene.CreateEntity("MainCamera");
    auto&        camComp   = registry.emplace<CameraComponent>(camEntity);
    camComp.isPrimary      = true;
    const f32 initialAspect = static_cast<f32>(swapchain->GetWidth()) / static_cast<f32>(swapchain->GetHeight());
    (void)camComp.camera.SetPerspective(math::ToRadians(60.0f), initialAspect, 0.1f, 200.0f);
    camComp.camera.SetPosition(Vec3{0.0f, 1.4f, 3.6f});
    camComp.camera.LookAt(Vec3{0.0f, 0.0f, 0.0f});

    CameraController controller{};
    controller.mode             = opts.startFreeFly ? CameraControlMode::FreeFly : CameraControlMode::Orbit;
    controller.orbitTarget      = Vec3{0.0f, 0.0f, 0.0f};
    controller.orbitDistance    = 3.6f;
    controller.minOrbitDistance = 0.8f;
    controller.maxOrbitDistance = 40.0f;
    controller.moveSpeed        = 4.0f;
    controller.lookSensitivity  = 0.004f;
    controller.zoomSpeed        = 3.0f;

    // Auto-normalize scale if glTF model bounds are very large or very small
    f32  primaryScale = 1.0f;
    Vec3 primaryOffset{0.0f, 0.0f, 0.0f};
    if (loadedFromGltf && primaryMeshData.localBounds.IsValid()) {
        const Vec3 size      = primaryMeshData.localBounds.Size();
        const f32  maxExtent = std::max({size.x, size.y, size.z});
        if (maxExtent > kEpsilon) {
            primaryScale = 1.5f / maxExtent;
        }
        primaryOffset = -primaryMeshData.localBounds.Center() * primaryScale;
    }

    const Entity primaryEntity = scene.CreateEntity("PrimaryModel");
    auto&        primaryTf     = registry.get<TransformComponent>(primaryEntity);
    primaryTf.local.position   = primaryOffset;
    primaryTf.local.scale      = Vec3{primaryScale, primaryScale, primaryScale};
    registry.emplace<MeshComponent>(primaryEntity, MeshComponent{1U, 0U, primaryGpuMesh.localBounds, true});

    const Entity satelliteEntity = scene.CreateEntity("MetallicSatellite");
    (void)scene.SetParent(satelliteEntity, primaryEntity);
    auto& satelliteTf       = registry.get<TransformComponent>(satelliteEntity);
    const f32 invScale      = (primaryScale > kEpsilon) ? (1.0f / primaryScale) : 1.0f;
    satelliteTf.local.position = Vec3{1.35f * invScale, 0.25f * invScale, 0.0f};
    satelliteTf.local.scale    = Vec3{0.45f * invScale, 0.25f * invScale, 0.45f * invScale};
    registry.emplace<MeshComponent>(satelliteEntity, MeshComponent{2U, 1U, satelliteGpuMesh.localBounds, true});
    scene.MarkTransformDirty(primaryEntity);

    // 9. Interactive main loop
    InputState input{};
    bool       needsResize     = false;
    bool       debugLambert    = opts.startLambert;
    u64        presentedFrames = 0;
    f32        elapsedSeconds  = 0.0f;
    f32        spinAngle       = 0.0f;
    auto       lastTime        = std::chrono::steady_clock::now();

    IX_LOG_INFO("Mesh3DSandbox", "Initial mode: shading=%s | camera=%s",
                debugLambert ? "DebugLambert" : "PBR-Microfacet",
                (controller.mode == CameraControlMode::Orbit) ? "Orbit" : "FreeFly");

    while (window->IsOpen()) {
        const auto now = std::chrono::steady_clock::now();
        const f32  dt  = std::clamp(std::chrono::duration<f32>(now - lastTime).count(), 0.0001f, 0.1f);
        lastTime       = now;
        elapsedSeconds += dt;

        window->PollEvents(input);

        if (input.IsKeyPressed(KeyCode::Escape)) {
            window->RequestClose();
            break;
        }

        // Toggle PBR <-> Debug Lambert on Enter
        if (input.IsKeyPressed(KeyCode::Enter)) {
            debugLambert = !debugLambert;
            device->WaitIdle();
            materials[0].data.debugLambert = debugLambert;
            materials[1].data.debugLambert = debugLambert;
            (void)uploadAllMaterials();
            IX_LOG_INFO("Mesh3DSandbox", "Shading mode switched to: %s",
                        debugLambert ? "DebugLambert" : "PBR-Microfacet");
        }

        // Toggle Orbit <-> FreeFly on Left or Right
        if (input.IsKeyPressed(KeyCode::Left) || input.IsKeyPressed(KeyCode::Right)) {
            controller.mode = (controller.mode == CameraControlMode::Orbit)
                                  ? CameraControlMode::FreeFly
                                  : CameraControlMode::Orbit;
            IX_LOG_INFO("Mesh3DSandbox", "Camera mode switched to: %s",
                        (controller.mode == CameraControlMode::Orbit) ? "Orbit" : "FreeFly");
        }

        // Map InputState -> agnostic CameraControlInput
        CameraControlInput camInput{};
        camInput.moveForward = (input.IsKeyDown(KeyCode::W) ? 1.0f : 0.0f) - (input.IsKeyDown(KeyCode::S) ? 1.0f : 0.0f);
        camInput.moveRight   = (input.IsKeyDown(KeyCode::D) ? 1.0f : 0.0f) - (input.IsKeyDown(KeyCode::A) ? 1.0f : 0.0f);
        camInput.moveUp      = (input.IsKeyDown(KeyCode::Space) ? 1.0f : 0.0f) - (input.IsKeyDown(KeyCode::LeftCtrl) ? 1.0f : 0.0f);
        camInput.zoomDelta   = ((input.IsKeyDown(KeyCode::Up) ? 1.0f : 0.0f) - (input.IsKeyDown(KeyCode::Down) ? 1.0f : 0.0f)) * dt;
        camInput.sprint      = input.IsKeyDown(KeyCode::LeftShift);
        camInput.lookActive  = input.IsMouseButtonDown(MouseButton::Right);
        if (camInput.lookActive) {
            camInput.lookDeltaX = input.GetMouseDeltaX();
            camInput.lookDeltaY = input.GetMouseDeltaY();
        }
        controller.Update(camComp.camera, camInput, dt);

        // Animate parent rotation (child satellite orbits automatically via Scene hierarchy)
        spinAngle += 0.55f * dt;
        primaryTf.local.rotation = glm::angleAxis(spinAngle, kWorldUp);
        scene.MarkTransformDirty(primaryEntity);
        scene.UpdateWorldTransforms();

        if (window->ConsumeResizedFlag()) {
            needsResize = true;
        }

        if (window->IsMinimized() || window->GetWidth() == 0 || window->GetHeight() == 0) {
            (void)swapchain->Resize(0, 0);
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }

        if (needsResize) {
            const RhiResult r = swapchain->Resize(window->GetWidth(), window->GetHeight());
            if (r == RhiResult::Minimized) {
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
                continue;
            }
            if (r == RhiResult::Error) {
                IX_LOG_ERROR("Mesh3DSandbox", "Swapchain resize failed.");
                break;
            }
            const f32 newAspect = static_cast<f32>(swapchain->GetWidth()) / static_cast<f32>(swapchain->GetHeight());
            (void)camComp.camera.SetAspectRatio(newAspect);
            needsResize = false;
        }

        u32 imageIndex = 0;
        const RhiResult acquireRes = swapchain->AcquireNextImage(imageIndex);
        if (acquireRes == RhiResult::Minimized) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }
        if (acquireRes == RhiResult::OutOfDate) {
            needsResize = true;
            continue;
        }
        if (acquireRes == RhiResult::Error) {
            IX_LOG_ERROR("Mesh3DSandbox", "AcquireNextImage failed.");
            break;
        }

        // Update current frame-in-flight Scene UBO
        const u32 frameIdx = swapchain->GetCurrentFrameIndex();
        const SceneUniformData sceneUniform = BuildSceneUniform(
            camComp.camera,
            Vec3{0.55f, 0.85f, 0.45f},
            Vec3{1.0f, 0.97f, 0.92f},
            3.2f,
            0.22f,
            elapsedSeconds);
        if (!device->UploadBufferData(sceneUbos[frameIdx], &sceneUniform, sizeof(sceneUniform), 0)) {
            IX_LOG_ERROR("Mesh3DSandbox", "Failed to upload SceneUniformData.");
            break;
        }

        IRhiCommandList* cmd = device->BeginCommandList();
        if (cmd == nullptr) {
            IX_LOG_ERROR("Mesh3DSandbox", "BeginCommandList failed.");
            break;
        }

        RhiRenderPassBeginDesc rp{};
        rp.swapchain           = swapchain.get();
        rp.swapchainImageIndex = imageIndex;
        rp.colorLoadOp         = RhiLoadOp::Clear;
        rp.colorStoreOp        = RhiStoreOp::Store;
        rp.clearColor          = RhiClearColor{0.05f, 0.07f, 0.10f, 1.0f};
        rp.depth.enableDepth   = true;
        rp.depth.depthLoadOp   = RhiLoadOp::Clear;
        rp.depth.depthStoreOp  = RhiStoreOp::DontCare;
        rp.depth.clearDepth    = 1.0f;

        cmd->BeginRenderPass(rp);
        cmd->SetViewport(RhiViewport{
            0.0f, 0.0f,
            static_cast<f32>(swapchain->GetWidth()),
            static_cast<f32>(swapchain->GetHeight()),
            0.0f, 1.0f
        });
        cmd->SetScissor(RhiRect2D{0, 0, swapchain->GetWidth(), swapchain->GetHeight()});

        // CPU Frustum Culling + per-entity draw calls
        const Frustum frustum = camComp.camera.ComputeFrustum();
        auto          view    = registry.view<TransformComponent, MeshComponent>();
        for (const Entity entity : view) {
            const auto& tfComp   = view.get<TransformComponent>(entity);
            const auto& meshComp = view.get<MeshComponent>(entity);
            if (!meshComp.visible || meshComp.meshAssetId == 0U || meshComp.materialAssetId >= materials.size()) {
                continue;
            }

            const AABB worldBounds = meshComp.localBounds.TransformBy(tfComp.worldMatrix);
            if (!frustum.IntersectsAABB(worldBounds)) {
                continue;
            }

            const GpuMesh&     gpuMesh = (meshComp.meshAssetId == 1U) ? primaryGpuMesh : satelliteGpuMesh;
            const GpuMaterial& gpuMat  = materials[meshComp.materialAssetId];
            const RhiPipelineHandle activePipe =
                (gpuMat.data.doubleSided && doubleSidedPipeline.IsValid()) ? doubleSidedPipeline : opaquePipeline;

            const ObjectPushConstants push = BuildObjectPushConstants(tfComp.worldMatrix);
            cmd->BindPipeline(activePipe);
            (void)cmd->BindDescriptorSet(0, activePipe, sceneSets[frameIdx]);
            (void)cmd->BindDescriptorSet(1, activePipe, gpuMat.descriptorSet);
            (void)cmd->PushConstants(activePipe, RhiShaderStageFlags::Vertex, 0, sizeof(ObjectPushConstants), &push);
            cmd->BindVertexBuffer(0, gpuMesh.vertexBuffer, 0);
            cmd->BindIndexBuffer(gpuMesh.indexBuffer, 0, false);
            cmd->DrawIndexed(gpuMesh.indexCount, 1, 0, 0, 0);
        }

        cmd->EndRenderPass();

        if (!cmd->End() || !device->SubmitCommandList(cmd, swapchain.get(), imageIndex)) {
            IX_LOG_ERROR("Mesh3DSandbox", "CommandList End or Submit failed.");
            break;
        }

        const RhiResult presentRes = swapchain->Present(imageIndex);
        if (presentRes == RhiResult::OutOfDate || presentRes == RhiResult::Suboptimal ||
            acquireRes == RhiResult::Suboptimal) {
            needsResize = true;
        } else if (presentRes == RhiResult::Error) {
            IX_LOG_ERROR("Mesh3DSandbox", "Present failed.");
            break;
        }

        ++presentedFrames;
        if (opts.maxFrames > 0 && presentedFrames >= opts.maxFrames) {
            window->RequestClose();
            break;
        }
    }

    cleanupAll();
    const RhiResourceStats stats = device->GetResourceStats();
    IX_LOG_INFO("Mesh3DSandbox", "Closed cleanly after %llu frames | liveLeaks=%s | gpuBytes=%zu",
                static_cast<unsigned long long>(presentedFrames),
                stats.HasLeaks() ? "YES" : "NO",
                stats.allocatedGpuBytes);

    swapchain.reset();
    device.reset();
    window.reset();
    return (stats.HasLeaks() || stats.allocatedGpuBytes != 0) ? 1 : 0;
}
