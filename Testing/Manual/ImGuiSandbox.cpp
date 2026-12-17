#include "ixion/core/Log.h"
#include "ixion/editor/ImGuiPlatformBridge.h"
#include "ixion/editor/ImGuiRhiRenderer.h"
#include "ixion/engine/Material.h"
#include "ixion/platform/Input.h"
#include "ixion/platform/Window.h"
#include "ixion/render/RenderGraph.h"
#include "ixion/rhi/IRhiDevice.h"

#include <imgui.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

using namespace ixion;

namespace {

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

u64 ParseMaxFrames(int argc, char** argv) noexcept {
    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        if (std::strncmp(arg, "--max-frames=", 13) == 0) {
            const long long val = std::strtoll(arg + 13, nullptr, 10);
            if (val > 0LL) {
                return static_cast<u64>(val);
            }
        }
    }
    return 0ULL;
}

} // namespace

int main(int argc, char** argv) {
    const u64 maxFrames = ParseMaxFrames(argc, argv);

    WindowDesc winDesc{};
    winDesc.title     = "Ixion ImGui RHI Sandbox (M6-1)";
    winDesc.width     = 1280;
    winDesc.height    = 720;
    winDesc.resizable = true;
    winDesc.headless  = false;

    auto window = CreatePlatformWindow(winDesc);
    if (window == nullptr || !window->IsOpen()) {
        IX_LOG_ERROR("ImGuiSandbox", "Failed to create platform window.");
        return 1;
    }

    RhiDeviceDesc devDesc{};
    devDesc.preferredBackend  = RhiBackend::Vulkan;
    devDesc.appName           = "IxionImGuiSandbox";
    devDesc.enableValidation  = true;
    devDesc.preferDiscreteGpu = true;

    auto device = CreateRhiDevice(devDesc);
    if (device == nullptr) {
        IX_LOG_ERROR("ImGuiSandbox", "Failed to initialize RHI device.");
        return 1;
    }

    RhiSwapchainDesc scDesc{};
    scDesc.windowHandle    = window->GetNativeHandle();
    scDesc.width           = window->GetWidth();
    scDesc.height          = window->GetHeight();
    scDesc.presentMode     = RhiPresentMode::Fifo;
    scDesc.preferredFormat = RhiFormat::BGRA8_SRGB;
    scDesc.enableDepth     = false;

    auto swapchain = device->CreateSwapchain(scDesc);
    if (swapchain == nullptr) {
        IX_LOG_ERROR("ImGuiSandbox", "Failed to create swapchain.");
        return 1;
    }

    std::vector<u32> vertSpirv{};
    std::vector<u32> fragSpirv{};
    const std::string shaderDir = IXION_EDITOR_SHADER_DIR;
    if (!LoadSpirvFile(shaderDir + "/imgui.vert.spv", vertSpirv) ||
        !LoadSpirvFile(shaderDir + "/imgui.frag.spv", fragSpirv)) {
        IX_LOG_ERROR("ImGuiSandbox", "Failed to load compiled ImGui SPIR-V shaders from '%s'.", shaderDir.c_str());
        return 1;
    }

    ImGuiContext* imguiCtx = ImGui::CreateContext();
    ImGui::SetCurrentContext(imguiCtx);
    ImGuiIO& io    = ImGui::GetIO();
    io.IniFilename = nullptr;
    ImGui::StyleColorsDark();

    ImGuiPlatformBridge bridge{};
    bridge.ConfigureIo(io, true);

    ImGuiRhiConfig rhiCfg{};
    rhiCfg.colorFormat           = swapchain->GetFormat();
    rhiCfg.maxFramesInFlight     = swapchain->GetMaxFramesInFlight();
    rhiCfg.maxRegisteredTextures = 64U;

    ImGuiRhiRenderer imguiRenderer{};
    if (!imguiRenderer.Initialize(*device, rhiCfg, vertSpirv, fragSpirv)) {
        IX_LOG_ERROR("ImGuiSandbox", "Failed to initialize ImGuiRhiRenderer.");
        ImGui::DestroyContext(imguiCtx);
        return 1;
    }

    // Create offscreen RHI texture preview (exact pattern for M6-2 3D Viewport)
    const ImageData checkerImg = CreateCheckerboardImage(256, 256, 32);
    const RhiTextureHandle previewTex = device->CreateTexture(RhiTextureDesc{
        checkerImg.width,
        checkerImg.height,
        1U,
        RhiFormat::RGBA8_SRGB,
        RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst,
        "SandboxCheckerPreview"
    });
    if (!previewTex.IsValid() ||
        !device->UploadTextureData(previewTex,
                                   checkerImg.pixels.data(),
                                   checkerImg.pixels.size(),
                                   checkerImg.width,
                                   checkerImg.height,
                                   RhiFormat::RGBA8_SRGB)) {
        IX_LOG_ERROR("ImGuiSandbox", "Failed to create/upload offscreen preview texture.");
        if (previewTex.IsValid()) {
            device->DestroyTexture(previewTex);
        }
        imguiRenderer.Shutdown();
        ImGui::DestroyContext(imguiCtx);
        return 1;
    }

    const u64 previewTexId = imguiRenderer.RegisterTexture(previewTex, true);
    if (previewTexId == 0ULL) {
        IX_LOG_ERROR("ImGuiSandbox", "Failed to register preview texture with ImGuiRhiRenderer.");
        device->DestroyTexture(previewTex);
        imguiRenderer.Shutdown();
        ImGui::DestroyContext(imguiCtx);
        return 1;
    }

    RenderGraph graph(*device);
    InputState  input{};

    char  textBuf[128]      = "Ixion Editor M6-1 (UTF-8)";
    f32   sliderValue       = 0.5f;
    f32   clearTint[3]      = {0.08f, 0.09f, 0.11f};
    bool  enableWirePreview = false;
    bool  showDemoWindow    = false;
    f32   accumScrollY      = 0.0f;
    u64   renderedFrames    = 0ULL;

    auto lastTime = std::chrono::steady_clock::now();

    while (window->IsOpen()) {
        if (maxFrames > 0ULL && renderedFrames >= maxFrames) {
            break;
        }

        window->PollEvents(input);
        if (!window->IsOpen()) {
            break;
        }

        if (window->IsMinimized()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }

        if (window->ConsumeResizedFlag()) {
            const u32 newW = window->GetWidth();
            const u32 newH = window->GetHeight();
            if (newW > 0U && newH > 0U) {
                device->WaitIdle();
                (void)swapchain->Resize(newW, newH);
            }
        }

        const auto now = std::chrono::steady_clock::now();
        const f32  dt  = std::chrono::duration<f32>(now - lastTime).count();
        lastTime       = now;

        accumScrollY += input.GetMouseScrollY();

        bridge.BeginFrame(*window, input, dt, swapchain->GetWidth(), swapchain->GetHeight());
        if (input.IsKeyPressed(KeyCode::Escape) && !bridge.WantCaptureKeyboard()) {
            window->RequestClose();
            break;
        }

        ImGui::NewFrame();
        ImGui::DockSpaceOverViewport(0, ImGui::GetMainViewport(), ImGuiDockNodeFlags_PassthruCentralNode);

        if (ImGui::Begin("Inspector / Input Test")) {
            ImGui::Text("Frame: %llu | ContentScale: %.2f",
                        static_cast<unsigned long long>(renderedFrames),
                        bridge.GetContentScale());
            ImGui::Separator();
            ImGui::InputText("UTF-8 Text", textBuf, sizeof(textBuf));
            ImGui::SliderFloat("Slider", &sliderValue, 0.0f, 1.0f);
            ImGui::ColorEdit3("Clear Color", clearTint);
            ImGui::Checkbox("Wireframe Capable Flag", &enableWirePreview);
            ImGui::Checkbox("Show ImGui Demo Window", &showDemoWindow);
            ImGui::Separator();
            ImGui::Text("Mouse: (%.1f, %.1f) | ScrollY: %.2f (total %.2f)",
                        input.GetMouseX(), input.GetMouseY(),
                        input.GetMouseScrollY(), accumScrollY);
            ImGui::Text("Capture Mouse: %s | Capture Keyboard: %s",
                        bridge.WantCaptureMouse() ? "YES" : "NO",
                        bridge.WantCaptureKeyboard() ? "YES" : "NO");
            ImGui::Text("Keys: W=%d A=%d S=%d D=%d Ctrl=%d Shift=%d",
                        input.IsKeyDown(KeyCode::W) ? 1 : 0,
                        input.IsKeyDown(KeyCode::A) ? 1 : 0,
                        input.IsKeyDown(KeyCode::S) ? 1 : 0,
                        input.IsKeyDown(KeyCode::D) ? 1 : 0,
                        (input.IsKeyDown(KeyCode::LeftCtrl) || input.IsKeyDown(KeyCode::RightCtrl)) ? 1 : 0,
                        (input.IsKeyDown(KeyCode::LeftShift) || input.IsKeyDown(KeyCode::RightShift)) ? 1 : 0);
        }
        ImGui::End();

        if (ImGui::Begin("Offscreen RHI Texture Preview")) {
            ImGui::Text("Registered RhiTextureHandle ID: %llu (256x256 RGBA8_SRGB)",
                        static_cast<unsigned long long>(previewTexId));
            ImGui::Image(ImTextureRef(static_cast<ImTextureID>(previewTexId)), ImVec2(256.0f, 256.0f));
        }
        ImGui::End();

        if (showDemoWindow) {
            ImGui::ShowDemoWindow(&showDemoWindow);
        }

        ImGui::Render();

        u32 imageIndex = 0U;
        const RhiResult acquireRes = swapchain->AcquireNextImage(imageIndex);
        if (acquireRes == RhiResult::OutOfDate || acquireRes == RhiResult::Suboptimal) {
            device->WaitIdle();
            (void)swapchain->Resize(window->GetWidth(), window->GetHeight());
            continue;
        }
        if (acquireRes == RhiResult::Minimized) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }
        if (acquireRes != RhiResult::Success) {
            IX_LOG_ERROR("ImGuiSandbox", "AcquireNextImage failed (%s).", ToString(acquireRes));
            break;
        }

        const u32   frameSlot = swapchain->GetCurrentFrameIndex();
        ImDrawData* drawData  = ImGui::GetDrawData();
        if (!imguiRenderer.PrepareFrame(frameSlot, drawData)) {
            IX_LOG_ERROR("ImGuiSandbox", "ImGuiRhiRenderer::PrepareFrame failed.");
            break;
        }

        graph.Reset();
        const RgTextureHandle rgSwapchain = graph.ImportSwapchain("Swapchain", swapchain.get(), imageIndex);

        struct OverlayPassData {
            ImGuiRhiRenderer* rendererPtr = nullptr;
            ImDrawData*       drawDataPtr = nullptr;
            u32               slot        = 0U;
        };

        const RhiClearColor clearCol{clearTint[0], clearTint[1], clearTint[2], 1.0f};
        graph.AddPass<OverlayPassData>(
            "ImGuiSandboxPass",
            RgPassType::Graphics,
            [rgSwapchain, clearCol, &imguiRenderer, drawData, frameSlot](RgPassBuilder& builder, OverlayPassData& data) {
                data.rendererPtr = &imguiRenderer;
                data.drawDataPtr = drawData;
                data.slot        = frameSlot;
                builder.WriteTexture(rgSwapchain,
                                     RgTextureUsage::ColorAttachment,
                                     RhiTextureSubresourceRange{},
                                     RhiLoadOp::Clear,
                                     clearCol);
                builder.SetSideEffect(true);
            },
            [](const OverlayPassData& data, const RgPassContext& passCtx) {
                data.rendererPtr->RenderDrawData(passCtx.GetCommandList(), data.slot, data.drawDataPtr);
            });

        if (!graph.Compile()) {
            IX_LOG_ERROR("ImGuiSandbox", "RenderGraph::Compile failed.");
            break;
        }

        IRhiCommandList* cmd = device->BeginCommandList();
        if (cmd == nullptr) {
            IX_LOG_ERROR("ImGuiSandbox", "BeginCommandList failed.");
            break;
        }

        if (!graph.Execute(*cmd, frameSlot) || !cmd->End() ||
            !device->SubmitCommandList(cmd, swapchain.get(), imageIndex)) {
            IX_LOG_ERROR("ImGuiSandbox", "Command execution/submission failed.");
            break;
        }

        const RhiResult presentRes = swapchain->Present(imageIndex);
        if (presentRes == RhiResult::OutOfDate || presentRes == RhiResult::Suboptimal) {
            device->WaitIdle();
            (void)swapchain->Resize(window->GetWidth(), window->GetHeight());
        } else if (presentRes != RhiResult::Success && presentRes != RhiResult::Minimized) {
            IX_LOG_ERROR("ImGuiSandbox", "Present failed (%s).", ToString(presentRes));
            break;
        }

        ++renderedFrames;
    }

    device->WaitIdle();
    graph.Shutdown();
    imguiRenderer.UnregisterTexture(previewTexId);
    imguiRenderer.Shutdown();
    device->DestroyTexture(previewTex);
    swapchain.reset();
    ImGui::DestroyContext(imguiCtx);

    const RhiResourceStats stats = device->GetResourceStats();
    std::printf("Closed cleanly after %llu frames | liveLeaks=%s | gpuBytes=%zu\n",
                static_cast<unsigned long long>(renderedFrames),
                stats.HasLeaks() ? "YES" : "NO",
                stats.allocatedGpuBytes);
    return (stats.HasLeaks() || stats.allocatedGpuBytes != 0U) ? 1 : 0;
}
