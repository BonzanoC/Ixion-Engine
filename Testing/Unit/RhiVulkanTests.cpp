#include "ixion/core/Log.h"
#include "ixion/rhi/IRhiDevice.h"

#include <array>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

using namespace ixion;

namespace {

int g_failedChecks = 0;

void Check(bool condition, const char* name, int line) noexcept {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] %s (line %d)\n", name, line);
        ++g_failedChecks;
    }
}

#define IX_TEST_CHECK(cond) Check((cond), #cond, __LINE__)

struct TestVertex {
    f32 pos[2];
    f32 color[3];
};

bool LoadSpirvFile(const std::string& path, std::vector<u32>& outWords) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        return false;
    }

    const std::streamsize byteSize = file.tellg();
    if (byteSize <= 0 || (byteSize % 4) != 0) {
        return false;
    }

    outWords.resize(static_cast<usize>(byteSize / 4));
    file.seekg(0, std::ios::beg);
    file.read(reinterpret_cast<char*>(outWords.data()), byteSize);
    return file.good();
}

void TestBuffersVmaAndUploads(IRhiDevice& device) {
    // 1. GpuOnly Vertex Buffer (staging buffer path on discrete GPUs, direct on UMA)
    const std::array<TestVertex, 3> triangleVerts{{
        {{ 0.0f, -0.5f}, {1.0f, 0.2f, 0.2f}},
        {{-0.5f,  0.5f}, {0.2f, 1.0f, 0.2f}},
        {{ 0.5f,  0.5f}, {0.2f, 0.4f, 1.0f}}
    }};

    const RhiBufferDesc vbDesc{
        sizeof(triangleVerts),
        RhiBufferUsage::Vertex | RhiBufferUsage::TransferDst,
        RhiMemoryUsage::GpuOnly,
        "TestTriangleVB"
    };
    const RhiBufferHandle vb = device.CreateBuffer(vbDesc);
    IX_TEST_CHECK(vb.IsValid());
    IX_TEST_CHECK(device.GetResourceStats().liveBuffers == 1);
    IX_TEST_CHECK(device.GetResourceStats().allocatedGpuBytes >= sizeof(triangleVerts));

    IX_TEST_CHECK(device.UploadBufferData(vb, triangleVerts.data(), sizeof(triangleVerts), 0));
    IX_TEST_CHECK(!device.UploadBufferData(vb, triangleVerts.data(), sizeof(triangleVerts), 16)); // Out of bounds

    // 2. CpuToGpu Uniform Buffer (direct mapped write path)
    const std::array<f32, 16> identityMat{
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1
    };
    const RhiBufferDesc uboDesc{
        sizeof(identityMat),
        RhiBufferUsage::Uniform,
        RhiMemoryUsage::CpuToGpu,
        "TestUBO"
    };
    const RhiBufferHandle ubo = device.CreateBuffer(uboDesc);
    IX_TEST_CHECK(ubo.IsValid());
    IX_TEST_CHECK(device.UploadBufferData(ubo, identityMat.data(), sizeof(identityMat), 0));
    IX_TEST_CHECK(device.GetResourceStats().liveBuffers == 2);

    // 3. Stale handle protection
    device.DestroyBuffer(vb);
    IX_TEST_CHECK(!device.UploadBufferData(vb, triangleVerts.data(), sizeof(triangleVerts), 0));
    device.DestroyBuffer(ubo);
    IX_TEST_CHECK(device.GetResourceStats().liveBuffers == 0);
}

void TestTexturesShadersAndPipeline(IRhiDevice& device) {
    // 1. Color & Depth textures via VMA
    const RhiTextureHandle colorTex = device.CreateTexture(RhiTextureDesc{
        256, 256, 1, RhiFormat::RGBA8_SRGB,
        RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst,
        "TestColorTex"
    });
    const RhiTextureHandle depthTex = device.CreateTexture(RhiTextureDesc{
        256, 256, 1, RhiFormat::D32_FLOAT,
        RhiTextureUsage::DepthStencil,
        "TestDepthTex"
    });
    IX_TEST_CHECK(colorTex.IsValid());
    IX_TEST_CHECK(depthTex.IsValid());
    IX_TEST_CHECK(device.GetResourceStats().liveTextures == 2);

    // 2. Invalid SPIR-V rejected, real SPIR-V accepted
    const std::array<u32, 2> badSpirv{0x12345678U, 0U};
    IX_TEST_CHECK(!device.CreateShader(RhiShaderDesc{RhiShaderStage::Vertex, badSpirv, "main", "Bad"}).IsValid());

    std::vector<u32> vertSpirv{};
    std::vector<u32> fragSpirv{};
    const std::string shaderDir = IXION_TEST_SHADER_DIR;
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/rhi_test.vert.spv", vertSpirv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/rhi_test.frag.spv", fragSpirv));

    const RhiShaderHandle vs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Vertex, vertSpirv, "main", "TestVS"});
    const RhiShaderHandle fs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Fragment, fragSpirv, "main", "TestFS"});
    IX_TEST_CHECK(vs.IsValid());
    IX_TEST_CHECK(fs.IsValid());

    // 3. Graphics pipeline with vertex input layout & CCW culling
    const std::array<RhiVertexBinding, 1> bindings{{
        {0, static_cast<u32>(sizeof(TestVertex)), false}
    }};
    const std::array<RhiVertexAttribute, 2> attributes{{
        {0, 0, RhiFormat::R32G32_FLOAT, 0},
        {1, 0, RhiFormat::R32G32B32_FLOAT, static_cast<u32>(offsetof(TestVertex, color))}
    }};

    RhiGraphicsPipelineDesc pipeDesc{};
    pipeDesc.vertexShader     = vs;
    pipeDesc.fragmentShader   = fs;
    pipeDesc.vertexBindings   = bindings;
    pipeDesc.vertexAttributes = attributes;
    pipeDesc.topology         = RhiPrimitiveTopology::TriangleList;
    pipeDesc.cullMode         = RhiCullMode::Back;
    pipeDesc.frontFace        = RhiFrontFace::CounterClockwise;
    pipeDesc.colorFormat      = RhiFormat::BGRA8_SRGB;
    pipeDesc.depthFormat      = RhiFormat::D32_FLOAT;
    pipeDesc.depthTestEnable  = true;
    pipeDesc.depthWriteEnable = true;

    const RhiPipelineHandle pipe = device.CreateGraphicsPipeline(pipeDesc);
    IX_TEST_CHECK(pipe.IsValid());
    IX_TEST_CHECK(device.GetResourceStats().livePipelines == 1);

    // 4. Clean teardown and leak verification
    device.WaitIdle();
    device.DestroyPipeline(pipe);
    device.DestroyShader(fs);
    device.DestroyShader(vs);
    device.DestroyTexture(depthTex);
    device.DestroyTexture(colorTex);

    const RhiResourceStats finalStats = device.GetResourceStats();
    IX_TEST_CHECK(!finalStats.HasLeaks());
    IX_TEST_CHECK(finalStats.allocatedGpuBytes == 0);
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion RHI Vulkan Resource (VMA + Buffer + Texture + Pipeline) test suite...");

    RhiDeviceDesc desc{};
    desc.preferredBackend  = RhiBackend::Vulkan;
    desc.appName           = "IxionRhiVulkanTests";
    desc.enableValidation  = true;
    desc.preferDiscreteGpu = true;

    auto device = CreateRhiDevice(desc);
    IX_TEST_CHECK(device != nullptr);
    if (device != nullptr) {
        IX_TEST_CHECK(device->GetBackend() == RhiBackend::Vulkan);
        const GpuCapabilities gpu = device->GetGpuCapabilities();
        IX_TEST_CHECK(gpu.probed);
        IX_TEST_CHECK(gpu.supportsVulkan);
        IX_TEST_CHECK(gpu.vramBytes > 0);

        TestBuffersVmaAndUploads(*device);
        TestTexturesShadersAndPipeline(*device);
    }

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL RHI VULKAN TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "RHI VULKAN TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}