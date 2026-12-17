#include "ixion/core/Log.h"
#include "ixion/editor/ImGuiPlatformBridge.h"
#include "ixion/editor/ImGuiRhiRenderer.h"
#include "ixion/engine/Material.h"
#include "ixion/platform/Input.h"
#include "ixion/platform/Window.h"
#include "ixion/render/RenderGraph.h"
#include "ixion/rhi/IRhiDevice.h"

#include <imgui.h>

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

#if defined(IXION_HAS_VULKAN_IMGUI_TESTS)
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
#endif

void TestImGuiRhiNullLifecycleAndBufferGrowth() {
    RhiDeviceDesc devDesc{};
    devDesc.preferredBackend = RhiBackend::Null;
    auto device = CreateRhiDevice(devDesc);
    IX_TEST_CHECK(device != nullptr);
    if (device == nullptr) {
        return;
    }

    WindowDesc winDesc{};
    winDesc.title    = "ImGuiNullTest";
    winDesc.width    = 1280;
    winDesc.height   = 720;
    winDesc.headless = true;
    auto window = CreatePlatformWindow(winDesc);
    IX_TEST_CHECK(window != nullptr);

    RhiSwapchainDesc scDesc{};
    scDesc.windowHandle    = window->GetNativeHandle();
    scDesc.width           = window->GetWidth();
    scDesc.height          = window->GetHeight();
    scDesc.preferredFormat = RhiFormat::BGRA8_SRGB;
    scDesc.enableDepth     = false;
    auto swapchain = device->CreateSwapchain(scDesc);
    IX_TEST_CHECK(swapchain != nullptr);

    ImGuiContext* ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(ctx);
    ImGuiIO& io    = ImGui::GetIO();
    io.IniFilename = nullptr;

    ImGuiPlatformBridge bridge{};
    bridge.ConfigureIo(io, true);
    IX_TEST_CHECK((io.ConfigFlags & ImGuiConfigFlags_DockingEnable) != 0);
    IX_TEST_CHECK((io.ConfigFlags & ImGuiConfigFlags_NavEnableKeyboard) != 0);

    const std::array<u32, 4> fakeSpirv{kSpirvMagicNumber, 0x00010300U, 0U, 0U};
    ImGuiRhiConfig rhiCfg{};
    rhiCfg.colorFormat           = RhiFormat::BGRA8_SRGB;
    rhiCfg.maxFramesInFlight     = 2U;
    rhiCfg.maxRegisteredTextures = 32U;

    ImGuiRhiRenderer renderer{};
    IX_TEST_CHECK(renderer.Initialize(*device, rhiCfg, fakeSpirv, fakeSpirv));
    IX_TEST_CHECK(renderer.IsInitialized());

    // Register external texture (e.g. viewport preview)
    const RhiTextureHandle previewTex = device->CreateTexture(RhiTextureDesc{
        64, 64, 1, RhiFormat::RGBA8_SRGB,
        RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst,
        "PreviewTex"
    });
    IX_TEST_CHECK(previewTex.IsValid());
    const u64 previewTexId = renderer.RegisterTexture(previewTex, true);
    IX_TEST_CHECK(previewTexId != 0ULL);

    // Frame 0: basic window with text, input feeding, and registered texture
    InputState input{};
    input.BeginFrame();
    input.SetMousePosition(200.0f, 150.0f, 5.0f, 3.0f);
    input.AddMouseScroll(0.0f, 1.0f);
    input.SetKeyState(KeyCode::LeftCtrl, true);
    input.SetKeyState(KeyCode::S, true);
    input.AppendTextInput("Test");

    bridge.BeginFrame(*window, input, 1.0f / 60.0f);
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(16.0f, 16.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(400.0f, 300.0f), ImGuiCond_Always);
    if (ImGui::Begin("Null Test Panel")) {
        ImGui::Text("Hello Ixion ImGui!");
        ImGui::Image(ImTextureRef(static_cast<ImTextureID>(previewTexId)), ImVec2(64.0f, 64.0f));
    }
    ImGui::End();
    ImGui::Render();

    ImDrawData* drawData0 = ImGui::GetDrawData();
    IX_TEST_CHECK(drawData0 != nullptr && drawData0->TotalVtxCount > 0 && drawData0->TotalIdxCount > 0);
    IX_TEST_CHECK(renderer.PrepareFrame(0U, drawData0));

    const usize initialVbCap = renderer.GetVertexBufferCapacityBytes(0U);
    const usize initialIbCap = renderer.GetIndexBufferCapacityBytes(0U);
    IX_TEST_CHECK(initialVbCap > 0U && initialIbCap > 0U);

    // Font atlas texture must be registered by PrepareFrame and protected from UnregisterTexture
    const u64 fontTexId = static_cast<u64>(io.Fonts->TexRef.GetTexID());
    IX_TEST_CHECK(fontTexId != 0ULL);
    renderer.UnregisterTexture(fontTexId); // Must be ignored (managed texture)

    u32 imgIdx = 0U;
    IX_TEST_CHECK(swapchain->AcquireNextImage(imgIdx) == RhiResult::Success);
    IRhiCommandList* cmd = device->BeginCommandList();
    IX_TEST_CHECK(cmd != nullptr);
    RhiRenderPassBeginDesc rp{};
    rp.swapchain           = swapchain.get();
    rp.swapchainImageIndex = imgIdx;
    cmd->BeginRenderPass(rp);
    renderer.RenderDrawData(*cmd, 0U, drawData0);
    cmd->EndRenderPass();
    IX_TEST_CHECK(cmd->End());
    IX_TEST_CHECK(device->SubmitCommandList(cmd, swapchain.get(), imgIdx));
    IX_TEST_CHECK(swapchain->Present(imgIdx) == RhiResult::Success);

    // Frame 1: force VB/IB geometric growth by emitting > 4096 vertices (> 1500 quads)
    input.BeginFrame();
    bridge.BeginFrame(*window, input, 1.0f / 60.0f);
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(16.0f, 16.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(500.0f, 500.0f), ImGuiCond_Always);
    if (ImGui::Begin("Heavy UI Growth")) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        for (int i = 0; i < 1600; ++i) {
            const f32 x = static_cast<f32>((i % 40) * 10);
            const f32 y = static_cast<f32>((i / 40) * 10);
            dl->AddRectFilled(ImVec2(x, y), ImVec2(x + 8.0f, y + 8.0f), IM_COL32(200, 120, 60, 255));
        }
        ImGui::Image(ImTextureRef(static_cast<ImTextureID>(previewTexId)), ImVec2(64.0f, 64.0f));
    }
    ImGui::End();
    ImGui::Render();

    ImDrawData* drawData1 = ImGui::GetDrawData();
    IX_TEST_CHECK(drawData1 != nullptr && drawData1->TotalVtxCount > 4096);
    IX_TEST_CHECK(renderer.PrepareFrame(0U, drawData1));
    IX_TEST_CHECK(renderer.GetVertexBufferCapacityBytes(0U) > initialVbCap);
    IX_TEST_CHECK(renderer.GetIndexBufferCapacityBytes(0U) > initialIbCap);

    IX_TEST_CHECK(swapchain->AcquireNextImage(imgIdx) == RhiResult::Success);
    cmd = device->BeginCommandList();
    IX_TEST_CHECK(cmd != nullptr);
    rp.swapchainImageIndex = imgIdx;
    cmd->BeginRenderPass(rp);
    renderer.RenderDrawData(*cmd, 0U, drawData1);
    cmd->EndRenderPass();
    IX_TEST_CHECK(cmd->End());
    IX_TEST_CHECK(device->SubmitCommandList(cmd, swapchain.get(), imgIdx));
    IX_TEST_CHECK(swapchain->Present(imgIdx) == RhiResult::Success);

    // Clean teardown & leak check
    renderer.UnregisterTexture(previewTexId);
    renderer.UnregisterTexture(previewTexId); // Stale unregister must be safe no-op
    renderer.Shutdown();
    device->DestroyTexture(previewTex);
    ImGui::DestroyContext(ctx);

    const RhiResourceStats stats = device->GetResourceStats();
    IX_TEST_CHECK(!stats.HasLeaks());
    IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
}

#if defined(IXION_HAS_VULKAN_IMGUI_TESTS)
void TestImGuiRhiVulkanRenderGraphEndToEnd() {
    RhiDeviceDesc devDesc{};
    devDesc.preferredBackend  = RhiBackend::Vulkan;
    devDesc.appName           = "IxionImGuiRhiTests";
    devDesc.enableValidation  = true;
    devDesc.preferDiscreteGpu = true;

    auto device = CreateRhiDevice(devDesc);
    IX_TEST_CHECK(device != nullptr);
    if (device == nullptr) {
        return;
    }

    std::vector<u32> vertSpirv{};
    std::vector<u32> fragSpirv{};
    const std::string shaderDir = IXION_EDITOR_SHADER_DIR;
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/imgui.vert.spv", vertSpirv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/imgui.frag.spv", fragSpirv));
    if (vertSpirv.empty() || fragSpirv.empty()) {
        return;
    }

    WindowDesc winDesc{};
    winDesc.title    = "ImGuiVulkanOffscreenTest";
    winDesc.width    = 640;
    winDesc.height   = 360;
    winDesc.headless = true;
    auto window = CreatePlatformWindow(winDesc);
    IX_TEST_CHECK(window != nullptr);

    ImGuiContext* ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(ctx);
    ImGuiIO& io    = ImGui::GetIO();
    io.IniFilename = nullptr;

    ImGuiPlatformBridge bridge{};
    bridge.ConfigureIo(io, true);

    ImGuiRhiConfig rhiCfg{};
    rhiCfg.colorFormat           = RhiFormat::BGRA8_SRGB;
    rhiCfg.maxFramesInFlight     = 2U;
    rhiCfg.maxRegisteredTextures = 16U;

    ImGuiRhiRenderer renderer{};
    IX_TEST_CHECK(renderer.Initialize(*device, rhiCfg, vertSpirv, fragSpirv));

    // Create and upload an offscreen RGBA8_SRGB checkerboard texture (viewport pattern)
    const ImageData checker = CreateCheckerboardImage(64, 64, 8);
    IX_TEST_CHECK(checker.IsValid());
    const RhiTextureHandle offscreenViewportTex = device->CreateTexture(RhiTextureDesc{
        checker.width, checker.height, 1U, RhiFormat::RGBA8_SRGB,
        RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst,
        "OffscreenViewportTex"
    });
    IX_TEST_CHECK(offscreenViewportTex.IsValid());
    IX_TEST_CHECK(device->UploadTextureData(
        offscreenViewportTex, checker.pixels.data(), checker.pixels.size(),
        checker.width, checker.height, RhiFormat::RGBA8_SRGB));

    const u64 viewportTexId = renderer.RegisterTexture(offscreenViewportTex, true);
    IX_TEST_CHECK(viewportTexId != 0ULL);

    // Offscreen BGRA8_SRGB render target to receive ImGuiOverlay pass via RenderGraph
    const RhiTextureDesc targetDesc{
        640U, 360U, 1U, RhiFormat::BGRA8_SRGB,
        RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled,
        "ImGuiOffscreenTarget"
    };
    const RhiTextureHandle targetTex = device->CreateTexture(targetDesc);
    IX_TEST_CHECK(targetTex.IsValid());

    {
        RenderGraph graph(*device);
        InputState  input{};

        for (u32 frame = 0U; frame < 2U; ++frame) {
            input.BeginFrame();
            bridge.BeginFrame(*window, input, 1.0f / 60.0f);

            ImGui::NewFrame();
            ImGui::DockSpaceOverViewport(0, ImGui::GetMainViewport(), ImGuiDockNodeFlags_PassthruCentralNode);
            ImGui::SetNextWindowPos(ImVec2(16.0f, 16.0f), ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowSize(ImVec2(320.0f, 240.0f), ImGuiCond_FirstUseEver);
            if (ImGui::Begin("Viewport Preview")) {
                ImGui::Text("Vulkan RenderGraph ImGui Frame %u", frame);
                ImGui::Image(ImTextureRef(static_cast<ImTextureID>(viewportTexId)), ImVec2(128.0f, 128.0f));
            }
            ImGui::End();
            ImGui::Render();

            ImDrawData* drawData = ImGui::GetDrawData();
            IX_TEST_CHECK(drawData != nullptr && drawData->TotalVtxCount > 0);
            // PrepareFrame MUST be called outside RenderGraph/RenderPass
            IX_TEST_CHECK(renderer.PrepareFrame(frame, drawData));

            graph.Reset();
            const RgTextureHandle rgTarget = graph.ImportTexture(
                "ImGuiTarget",
                targetTex,
                targetDesc,
                (frame == 0U) ? RhiTextureLayout::Undefined : RhiTextureLayout::ShaderReadOnly,
                RhiTextureLayout::ShaderReadOnly);
            IX_TEST_CHECK(rgTarget.IsValid());

            struct OverlayPassData {
                ImGuiRhiRenderer* rendererPtr = nullptr;
                ImDrawData*       drawDataPtr = nullptr;
                u32               frameIdx    = 0U;
            };

            const bool added = graph.AddPass<OverlayPassData>(
                "ImGuiOverlayPass",
                RgPassType::Graphics,
                [rgTarget, &renderer, drawData, frame](RgPassBuilder& builder, OverlayPassData& data) {
                    data.rendererPtr = &renderer;
                    data.drawDataPtr = drawData;
                    data.frameIdx    = frame;
                    builder.WriteTexture(rgTarget,
                                         RgTextureUsage::ColorAttachment,
                                         RhiTextureSubresourceRange{},
                                         RhiLoadOp::Clear,
                                         RhiClearColor{0.08f, 0.09f, 0.11f, 1.0f});
                    builder.SetSideEffect(true);
                },
                [](const OverlayPassData& data, const RgPassContext& passCtx) {
                    data.rendererPtr->RenderDrawData(passCtx.GetCommandList(), data.frameIdx, data.drawDataPtr);
                });
            IX_TEST_CHECK(added);
            IX_TEST_CHECK(graph.Compile());

            IRhiCommandList* cmd = device->BeginCommandList();
            IX_TEST_CHECK(cmd != nullptr);
            IX_TEST_CHECK(graph.Execute(*cmd, frame));
            IX_TEST_CHECK(cmd->End());
            IX_TEST_CHECK(device->SubmitCommandList(cmd, nullptr, 0U));
        }

        device->WaitIdle();
        graph.Shutdown();
    }

    renderer.UnregisterTexture(viewportTexId);
    renderer.Shutdown();
    device->DestroyTexture(targetTex);
    device->DestroyTexture(offscreenViewportTex);
    ImGui::DestroyContext(ctx);

    const RhiResourceStats stats = device->GetResourceStats();
    IX_TEST_CHECK(!stats.HasLeaks());
    IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
}
#endif

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion ImGui RHI Renderer & Platform Bridge test suite...");

    TestImGuiRhiNullLifecycleAndBufferGrowth();

#if defined(IXION_HAS_VULKAN_IMGUI_TESTS)
    TestImGuiRhiVulkanRenderGraphEndToEnd();
#endif

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL IMGUI RHI TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "IMGUI RHI TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}
