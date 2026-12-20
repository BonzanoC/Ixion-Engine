#include "ixion/core/Log.h"
#include "ixion/core/MemoryBudget.h"
#include "ixion/render/RenderGraph.h"
#include "ixion/rhi/IRhiDevice.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace ixion;

namespace {

int g_failedChecks = 0;

void Check(bool condition, const char* expr, int line) noexcept {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] %s (line %d)\n", expr, line);
        ++g_failedChecks;
    }
}

#define IX_TEST_CHECK(cond) Check((cond), #cond, __LINE__)

const RgCompiledPassInfo* FindPassInfo(std::span<const RgCompiledPassInfo> passes, const char* name) noexcept {
    for (const RgCompiledPassInfo& info : passes) {
        if (info.name != nullptr && std::strcmp(info.name, name) == 0) {
            return &info;
        }
    }
    return nullptr;
}

std::unique_ptr<IRhiDevice> CreateNullDevice() noexcept {
    RhiDeviceDesc desc{};
    desc.preferredBackend = RhiBackend::Null;
    desc.appName          = "IxionRenderGraphTests";
    desc.enableValidation = false;
    return CreateRhiDevice(desc);
}

void TestAbiLayout() {
    static_assert(sizeof(RgTextureHandle) == 8 && alignof(RgTextureHandle) == 4, "RgTextureHandle ABI mismatch");
    static_assert(sizeof(RgBufferHandle) == 8 && alignof(RgBufferHandle) == 4, "RgBufferHandle ABI mismatch");

    const RgTextureHandle invalidTex{};
    const RgBufferHandle  invalidBuf{};
    IX_TEST_CHECK(!invalidTex.IsValid());
    IX_TEST_CHECK(!invalidBuf.IsValid());

    const RgTextureHandle validTex{0U, 1U};
    const RgBufferHandle  validBuf{2U, 3U};
    IX_TEST_CHECK(validTex.IsValid());
    IX_TEST_CHECK(validBuf.IsValid());
}

void TestTopologicalSortAndCycleDetection() {
    auto device = CreateNullDevice();
    IX_TEST_CHECK(device != nullptr);

    const RhiTextureDesc texDesc{64, 64, 1, RhiFormat::RGBA8_UNORM, RhiTextureUsage::ColorAttachment, "Tex"};
    const RhiTextureHandle importedPhysical = device->CreateTexture(texDesc);
    IX_TEST_CHECK(importedPhysical.IsValid());

    // 1. Reverse registration (C -> B -> A) must execute in A -> B -> C order.
    {
        RenderGraph graph(*device);
        const RgTextureHandle texAB  = graph.CreateTexture("TexAB", texDesc);
        const RgTextureHandle texBC  = graph.CreateTexture("TexBC", texDesc);
        const RgTextureHandle texOut = graph.ImportTexture("TexOut", importedPhysical, texDesc,
                                                           RhiTextureLayout::Undefined,
                                                           RhiTextureLayout::ShaderReadOnly);

        std::array<char, 4> order{};
        u32 orderIdx = 0U;

        struct OrderCapture {
            char* outBuf;
            u32*  outIdx;
            char  tag;
        };

        IX_TEST_CHECK(graph.AddPass<OrderCapture>(
            "PassC", RgPassType::Graphics,
            [&](RgPassBuilder& b, OrderCapture& d) {
                d = OrderCapture{order.data(), &orderIdx, 'C'};
                IX_TEST_CHECK(b.ReadTexture(texBC, RgTextureUsage::SampledFragment));
                IX_TEST_CHECK(b.WriteTexture(texOut, RgTextureUsage::ColorAttachment));
            },
            [](const OrderCapture& d, const RgPassContext&) {
                d.outBuf[(*d.outIdx)++] = d.tag;
            }));

        IX_TEST_CHECK(graph.AddPass<OrderCapture>(
            "PassB", RgPassType::Graphics,
            [&](RgPassBuilder& b, OrderCapture& d) {
                d = OrderCapture{order.data(), &orderIdx, 'B'};
                IX_TEST_CHECK(b.ReadTexture(texAB, RgTextureUsage::SampledFragment));
                IX_TEST_CHECK(b.WriteTexture(texBC, RgTextureUsage::ColorAttachment));
            },
            [](const OrderCapture& d, const RgPassContext&) {
                d.outBuf[(*d.outIdx)++] = d.tag;
            }));

        IX_TEST_CHECK(graph.AddPass<OrderCapture>(
            "PassA", RgPassType::Graphics,
            [&](RgPassBuilder& b, OrderCapture& d) {
                d = OrderCapture{order.data(), &orderIdx, 'A'};
                IX_TEST_CHECK(b.WriteTexture(texAB, RgTextureUsage::ColorAttachment));
            },
            [](const OrderCapture& d, const RgPassContext&) {
                d.outBuf[(*d.outIdx)++] = d.tag;
            }));

        IX_TEST_CHECK(graph.Compile());
        const RgCompiledStats& stats = graph.GetCompiledStats();
        IX_TEST_CHECK(stats.totalPasses == 3U);
        IX_TEST_CHECK(stats.executedPasses == 3U);
        IX_TEST_CHECK(stats.culledPasses == 0U);

        IRhiCommandList* cmd = device->BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);
        IX_TEST_CHECK(graph.Execute(*cmd, 0U));
        IX_TEST_CHECK(cmd->End());

        IX_TEST_CHECK(orderIdx == 3U);
        IX_TEST_CHECK(order[0] == 'A' && order[1] == 'B' && order[2] == 'C');
        graph.Shutdown();
    }

    // 2. Cycle A <-> B must fail Compile() explicitly.
    {
        RenderGraph graph(*device);
        const RgTextureHandle tex1 = graph.CreateTexture("CycleTex1", texDesc);
        const RgTextureHandle tex2 = graph.CreateTexture("CycleTex2", texDesc);

        IX_TEST_CHECK(graph.AddPass(
            "CycleA", RgPassType::Graphics,
            [&](RgPassBuilder& b) {
                b.ReadTexture(tex1, RgTextureUsage::SampledFragment);
                b.WriteTexture(tex2, RgTextureUsage::ColorAttachment);
            },
            [](const RgPassContext&) {}));

        IX_TEST_CHECK(graph.AddPass(
            "CycleB", RgPassType::Graphics,
            [&](RgPassBuilder& b) {
                b.ReadTexture(tex2, RgTextureUsage::SampledFragment);
                b.WriteTexture(tex1, RgTextureUsage::ColorAttachment);
            },
            [](const RgPassContext&) {}));

        IX_TEST_CHECK(!graph.Compile());
        graph.Shutdown();
    }

    device->DestroyTexture(importedPhysical);
    IX_TEST_CHECK(!device->GetResourceStats().HasLeaks());
}

void TestDeadPassCullingAndSideEffects() {
    auto device = CreateNullDevice();
    IX_TEST_CHECK(device != nullptr);

    const RhiTextureDesc colorDesc{32, 32, 1, RhiFormat::RGBA8_UNORM, RhiTextureUsage::ColorAttachment, "Out"};
    const RhiTextureHandle outPhysical = device->CreateTexture(colorDesc);

    RenderGraph graph(*device);
    const RgTextureHandle deadTex      = graph.CreateTexture("DeadTex", colorDesc);
    const RgTextureHandle producerTex  = graph.CreateTexture("ProducerTex", colorDesc);
    const RgTextureHandle importedOut  = graph.ImportTexture("ImportedOut", outPhysical, colorDesc,
                                                             RhiTextureLayout::Undefined);

    bool deadExecuted       = false;
    bool producerExecuted   = false;
    bool consumerExecuted   = false;
    bool sideEffectExecuted = false;

    IX_TEST_CHECK(graph.AddPass(
        "DeadPass", RgPassType::Graphics,
        [&](RgPassBuilder& b) {
            b.WriteTexture(deadTex, RgTextureUsage::ColorAttachment);
        },
        [deadPtr = &deadExecuted](const RgPassContext&) {
            *deadPtr = true;
        }));

    IX_TEST_CHECK(graph.AddPass(
        "ProducerPass", RgPassType::Graphics,
        [&](RgPassBuilder& b) {
            b.WriteTexture(producerTex, RgTextureUsage::ColorAttachment);
        },
        [prodPtr = &producerExecuted](const RgPassContext&) {
            *prodPtr = true;
        }));

    IX_TEST_CHECK(graph.AddPass(
        "ConsumerPass", RgPassType::Graphics,
        [&](RgPassBuilder& b) {
            b.ReadTexture(producerTex, RgTextureUsage::SampledFragment);
            b.WriteTexture(importedOut, RgTextureUsage::ColorAttachment);
        },
        [consPtr = &consumerExecuted](const RgPassContext&) {
            *consPtr = true;
        }));

    IX_TEST_CHECK(graph.AddPass(
        "SideEffectPass", RgPassType::Compute,
        [&](RgPassBuilder& b) {
            b.SetSideEffect(true);
        },
        [sidePtr = &sideEffectExecuted](const RgPassContext&) {
            *sidePtr = true;
        }));

    IX_TEST_CHECK(graph.Compile());
    const RgCompiledStats& stats = graph.GetCompiledStats();
    IX_TEST_CHECK(stats.totalPasses == 4U);
    IX_TEST_CHECK(stats.executedPasses == 3U);
    IX_TEST_CHECK(stats.culledPasses == 1U);

    const auto infos = graph.GetCompiledPasses();
    const RgCompiledPassInfo* deadInfo = FindPassInfo(infos, "DeadPass");
    IX_TEST_CHECK(deadInfo != nullptr && deadInfo->culled);

    IRhiCommandList* cmd = device->BeginCommandList();
    IX_TEST_CHECK(cmd != nullptr);
    IX_TEST_CHECK(graph.Execute(*cmd, 0U));
    IX_TEST_CHECK(cmd->End());

    IX_TEST_CHECK(!deadExecuted);
    IX_TEST_CHECK(producerExecuted);
    IX_TEST_CHECK(consumerExecuted);
    IX_TEST_CHECK(sideEffectExecuted);

    graph.Shutdown();
    device->DestroyTexture(outPhysical);
    IX_TEST_CHECK(!device->GetResourceStats().HasLeaks());
}

void TestTbdrLoadStoreOpInference() {
    auto device = CreateNullDevice();
    IX_TEST_CHECK(device != nullptr);

    const RhiTextureDesc colorDesc{128, 128, 1, RhiFormat::RGBA16_FLOAT, RhiTextureUsage::None, "Color"};
    const RhiTextureDesc depthDesc{128, 128, 1, RhiFormat::D32_FLOAT, RhiTextureUsage::None, "Depth"};
    const RhiTextureDesc outDesc{128, 128, 1, RhiFormat::RGBA8_UNORM, RhiTextureUsage::ColorAttachment, "ImportedOut"};
    const RhiTextureHandle outPhysical = device->CreateTexture(outDesc);

    RenderGraph graph(*device);
    const RgTextureHandle transientColor = graph.CreateTexture("TransientColor", colorDesc);
    const RgTextureHandle transientDepth = graph.CreateTexture("TransientDepth", depthDesc);
    const RgTextureHandle importedOut    = graph.ImportTexture("ImportedOut", outPhysical, outDesc,
                                                               RhiTextureLayout::Undefined);

    // Pass 1 writes transientColor (read by Pass 2) and transientDepth (dies in Pass 1).
    // Request LoadOp::Load on first use of transientColor -> must degrade to DontCare.
    IX_TEST_CHECK(graph.AddPass(
        "GBufferPass", RgPassType::Graphics,
        [&](RgPassBuilder& b) {
            b.WriteTexture(transientColor, RgTextureUsage::ColorAttachment, {}, RhiLoadOp::Load);
            b.WriteTexture(transientDepth, RgTextureUsage::DepthAttachment, {}, RhiLoadOp::Clear, {}, 1.0f);
        },
        [](const RgPassContext&) {}));

    // Pass 2 reads transientColor and writes importedOut.
    IX_TEST_CHECK(graph.AddPass(
        "ComposePass", RgPassType::Graphics,
        [&](RgPassBuilder& b) {
            b.ReadTexture(transientColor, RgTextureUsage::SampledFragment);
            b.WriteTexture(importedOut, RgTextureUsage::ColorAttachment, {}, RhiLoadOp::Clear);
        },
        [](const RgPassContext&) {}));

    IX_TEST_CHECK(graph.Compile());
    const auto infos = graph.GetCompiledPasses();

    const RgCompiledPassInfo* gbuffer = FindPassInfo(infos, "GBufferPass");
    const RgCompiledPassInfo* compose = FindPassInfo(infos, "ComposePass");
    IX_TEST_CHECK(gbuffer != nullptr && compose != nullptr);
    if (gbuffer != nullptr && compose != nullptr) {
        IX_TEST_CHECK(gbuffer->colorAttachmentCount == 1U);
        IX_TEST_CHECK(gbuffer->colorLoadOps[0] == RhiLoadOp::DontCare);
        IX_TEST_CHECK(gbuffer->colorStoreOps[0] == RhiStoreOp::Store); // Read by ComposePass
        IX_TEST_CHECK(gbuffer->hasDepthAttachment);
        IX_TEST_CHECK(gbuffer->depthLoadOp == RhiLoadOp::Clear);
        IX_TEST_CHECK(gbuffer->depthStoreOp == RhiStoreOp::DontCare);  // TBDR: transient depth ends here

        IX_TEST_CHECK(compose->colorAttachmentCount == 1U);
        IX_TEST_CHECK(compose->colorStoreOps[0] == RhiStoreOp::Store); // Imported texture always stores
    }

    IRhiCommandList* cmd = device->BeginCommandList();
    IX_TEST_CHECK(cmd != nullptr);
    IX_TEST_CHECK(graph.Execute(*cmd, 0U));
    IX_TEST_CHECK(cmd->End());

    graph.Shutdown();
    device->DestroyTexture(outPhysical);
    IX_TEST_CHECK(!device->GetResourceStats().HasLeaks());
}

void TestBarrierSynthesisAndEpilogue() {
    auto device = CreateNullDevice();
    IX_TEST_CHECK(device != nullptr);

    const RhiTextureDesc texDesc{64, 64, 1, RhiFormat::RGBA16_FLOAT, RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled, "Out"};
   
    const RhiTextureHandle outPhysical = device->CreateTexture(texDesc);

    RenderGraph graph(*device);
    const RgTextureHandle computeTex  = graph.CreateTexture("ComputeTex", RhiTextureDesc{64, 64, 1, RhiFormat::RGBA16_FLOAT, RhiTextureUsage::None, "CompTex"});
    const RgBufferHandle  computeBuf  = graph.CreateBuffer("ComputeBuf", RhiBufferDesc{256, RhiBufferUsage::None, RhiMemoryUsage::GpuOnly, "CompBuf"});
    const RgTextureHandle importedOut = graph.ImportTexture("ImportedOut", outPhysical, texDesc,
                                                            RhiTextureLayout::Undefined,
                                                            RhiTextureLayout::ShaderReadOnly);

    IX_TEST_CHECK(graph.AddPass(
        "ComputeWrite", RgPassType::Compute,
        [&](RgPassBuilder& b) {
            b.WriteTexture(computeTex, RgTextureUsage::StorageWriteCompute);
            b.WriteBuffer(computeBuf, RgBufferUsage::StorageWriteCompute);
        },
        [](const RgPassContext&) {}));

    IX_TEST_CHECK(graph.AddPass(
        "GraphicsOffscreen", RgPassType::Graphics,
        [&](RgPassBuilder& b) {
            b.ReadTexture(computeTex, RgTextureUsage::SampledFragment);
            b.ReadBuffer(computeBuf, RgBufferUsage::StorageReadFragment);
            b.WriteTexture(importedOut, RgTextureUsage::ColorAttachment);
        },
        [](const RgPassContext&) {}));

    IX_TEST_CHECK(graph.Compile());
    const RgCompiledStats& stats = graph.GetCompiledStats();
    IX_TEST_CHECK(stats.executedPasses == 2U);
    IX_TEST_CHECK(stats.bufferBarrierCount > 0U);
    IX_TEST_CHECK(stats.textureBarrierCount >= 3U); // Undefined->General, General->ShaderReadOnly, Undefined->Color, Epilogue Color->ShaderReadOnly

    IRhiCommandList* cmd = device->BeginCommandList();
    IX_TEST_CHECK(cmd != nullptr);
    IX_TEST_CHECK(graph.Execute(*cmd, 0U));
    IX_TEST_CHECK(cmd->End());

    graph.Shutdown();
    device->DestroyTexture(outPhysical);
    IX_TEST_CHECK(!device->GetResourceStats().HasLeaks());
}

void TestIntraFrameAliasingAndEviction() {
    auto device = CreateNullDevice();
    IX_TEST_CHECK(device != nullptr);

    const RhiTextureDesc desc{64, 64, 1, RhiFormat::RGBA16_FLOAT, RhiTextureUsage::None, "AliasTex"};
    const RhiTextureDesc outDesc{64, 64, 1, RhiFormat::RGBA8_UNORM, RhiTextureUsage::ColorAttachment, "Out"};
    const RhiTextureHandle outPhysical = device->CreateTexture(outDesc);

    // 1. Non-overlapping transient lifetimes [0, 0] and [1, 1] must alias to 1 physical texture.
    {
        RenderGraph graph(*device);
        const RgTextureHandle tA = graph.CreateTexture("TexA", desc);
        const RgTextureHandle tB = graph.CreateTexture("TexB", desc);
        const RgBufferHandle  sB = graph.CreateBuffer("SyncBuf", RhiBufferDesc{16, RhiBufferUsage::None, RhiMemoryUsage::GpuOnly, "Sync"});

        RhiTextureHandle physA{};
        RhiTextureHandle physB{};

        IX_TEST_CHECK(graph.AddPass(
            "Pass0", RgPassType::Compute,
            [&](RgPassBuilder& b) {
                b.WriteTexture(tA, RgTextureUsage::StorageWriteCompute);
                b.WriteBuffer(sB, RgBufferUsage::StorageWriteCompute);
            },
            [tA, outPtr = &physA](const RgPassContext& ctx) {
                *outPtr = ctx.GetTexture(tA);
            }));

        IX_TEST_CHECK(graph.AddPass(
            "Pass1", RgPassType::Compute,
            [&](RgPassBuilder& b) {
                b.ReadBuffer(sB, RgBufferUsage::StorageReadCompute);
                b.WriteTexture(tB, RgTextureUsage::StorageWriteCompute);
                b.SetSideEffect(true);
            },
            [tB, outPtr = &physB](const RgPassContext& ctx) {
                *outPtr = ctx.GetTexture(tB);
            }));

        IX_TEST_CHECK(graph.Compile());
        const RgCompiledStats& stats = graph.GetCompiledStats();
        IX_TEST_CHECK(stats.transientTexturesAllocated == 1U);
        IX_TEST_CHECK(stats.transientTexturesAliased >= 1U);
        IX_TEST_CHECK(graph.GetTransientLiveTextureCount() == 1U);

        IRhiCommandList* cmd = device->BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);
        IX_TEST_CHECK(graph.Execute(*cmd, 0U));
        IX_TEST_CHECK(cmd->End());
        IX_TEST_CHECK(physA.IsValid() && physB.IsValid() && physA == physB);

        // 2. Overlapping lifetimes [0, 1] and [0, 1] must allocate 2 distinct physical textures.
        graph.Reset();
        const RgTextureHandle ovA = graph.CreateTexture("OvA", desc);
        const RgTextureHandle ovB = graph.CreateTexture("OvB", desc);
        const RgTextureHandle out = graph.ImportTexture("Out", outPhysical, outDesc, RhiTextureLayout::Undefined);

        RhiTextureHandle physOvA{};
        RhiTextureHandle physOvB{};

        IX_TEST_CHECK(graph.AddPass(
            "OverlapWrite", RgPassType::Compute,
            [&](RgPassBuilder& b) {
                b.WriteTexture(ovA, RgTextureUsage::StorageWriteCompute);
                b.WriteTexture(ovB, RgTextureUsage::StorageWriteCompute);
            },
            [ovA, ovB, ptrA = &physOvA, ptrB = &physOvB](const RgPassContext& ctx) {
                *ptrA = ctx.GetTexture(ovA);
                *ptrB = ctx.GetTexture(ovB);
            }));

        IX_TEST_CHECK(graph.AddPass(
            "OverlapRead", RgPassType::Graphics,
            [&](RgPassBuilder& b) {
                b.ReadTexture(ovA, RgTextureUsage::SampledFragment);
                b.ReadTexture(ovB, RgTextureUsage::SampledFragment);
                b.WriteTexture(out, RgTextureUsage::ColorAttachment);
            },
            [](const RgPassContext&) {}));

        IX_TEST_CHECK(graph.Compile());
        IX_TEST_CHECK(graph.GetCompiledStats().transientTexturesAliased == 0U);

        cmd = device->BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);
        IX_TEST_CHECK(graph.Execute(*cmd, 1U));
        IX_TEST_CHECK(cmd->End());
        IX_TEST_CHECK(physOvA.IsValid() && physOvB.IsValid() && !(physOvA == physOvB));

        // 3. Eviction after idle frames: advance > evictionFrameThreshold frames without using old sizes.
        const u32 beforeIdleCount = graph.GetTransientLiveTextureCount();
        IX_TEST_CHECK(beforeIdleCount >= 2U);
        for (u32 f = 0U; f < 6U; ++f) {
            graph.Reset();
            IX_TEST_CHECK(graph.Compile());
        }
        IX_TEST_CHECK(graph.GetTransientLiveTextureCount() == 0U);
        IX_TEST_CHECK(graph.GetTransientLiveBufferCount() == 0U);

        graph.Shutdown();
    }

    device->DestroyTexture(outPhysical);
    const RhiResourceStats finalStats = device->GetResourceStats();
    IX_TEST_CHECK(!finalStats.HasLeaks());
    IX_TEST_CHECK(finalStats.allocatedGpuBytes == 0U);
}

void TestLinearAllocatorAndStrictMemoryBudget() {
    auto device = CreateNullDevice();
    IX_TEST_CHECK(device != nullptr);

    MemoryBudget budget;
    budget.ConfigureAsIfTier0(Megabytes(1));

    const RhiTextureDesc desc{64, 64, 1, RhiFormat::RGBA8_UNORM, RhiTextureUsage::ColorAttachment, "Target"};
    const RhiTextureHandle outPhysical = device->CreateTexture(desc);

    {
        RenderGraph graph(*device, Kilobytes(128), &budget);
        usize baselineArenaBytes = 0U;

        for (u32 frame = 0U; frame < 10U; ++frame) {
            graph.Reset();
            const RgTextureHandle mid = graph.CreateTexture("Mid", desc);
            const RgTextureHandle out = graph.ImportTexture("Out", outPhysical, desc,
                                                            RhiTextureLayout::Undefined,
                                                            RhiTextureLayout::ShaderReadOnly);

            IX_TEST_CHECK(graph.AddPass(
                "PassA", RgPassType::Graphics,
                [&](RgPassBuilder& b) {
                    b.WriteTexture(mid, RgTextureUsage::ColorAttachment);
                },
                [](const RgPassContext&) {}));

            IX_TEST_CHECK(graph.AddPass(
                "PassB", RgPassType::Graphics,
                [&](RgPassBuilder& b) {
                    b.ReadTexture(mid, RgTextureUsage::SampledFragment);
                    b.WriteTexture(out, RgTextureUsage::ColorAttachment);
                },
                [](const RgPassContext&) {}));

            IX_TEST_CHECK(graph.Compile());
            const usize used = graph.GetCompiledStats().arenaUsedBytes;
            IX_TEST_CHECK(used > 0U);
            if (frame == 0U) {
                baselineArenaBytes = used;
            } else {
                IX_TEST_CHECK(used == baselineArenaBytes);
            }

            IRhiCommandList* cmd = device->BeginCommandList();
            IX_TEST_CHECK(cmd != nullptr);
            IX_TEST_CHECK(graph.Execute(*cmd, frame));
            IX_TEST_CHECK(cmd->End());
        }

        graph.Shutdown();
    }

    // MemoryBudget reservation from LinearAllocator must be fully released on destruction.
    const MemoryBudgetStats bStats = budget.GetStats();
    IX_TEST_CHECK(bStats.currentBytes == 0U);
    IX_TEST_CHECK(bStats.failedAllocations == 0U);

    device->DestroyTexture(outPhysical);
    IX_TEST_CHECK(!device->GetResourceStats().HasLeaks());
}

void TestImportedSwapchainAndBuilderGuards() {
    auto device = CreateNullDevice();
    IX_TEST_CHECK(device != nullptr);

    RhiSwapchainDesc scDesc{};
    scDesc.windowHandle.backend = WsiBackend::Headless;
    scDesc.width                = 800U;
    scDesc.height               = 600U;
    scDesc.enableDepth          = true;
    auto swapchain = device->CreateSwapchain(scDesc);
    IX_TEST_CHECK(swapchain != nullptr);

    u32 imageIndex = 0U;
    IX_TEST_CHECK(swapchain->AcquireNextImage(imageIndex) == RhiResult::Success);

    RenderGraph graph(*device);
    const RgTextureHandle scHandle = graph.ImportSwapchain("Backbuffer", swapchain.get(), imageIndex);
    IX_TEST_CHECK(scHandle.IsValid());

    const RhiTextureDesc offDesc{800, 600, 1, RhiFormat::RGBA8_UNORM, RhiTextureUsage::None, "Off"};
    const RgTextureHandle offHandle = graph.CreateTexture("Off", offDesc);

    // Guard 1: Swapchain cannot be written in Compute pass.
    IX_TEST_CHECK(!graph.AddPass(
        "BadComputeSwapchain", RgPassType::Compute,
        [&](RgPassBuilder& b) {
            b.WriteTexture(scHandle, RgTextureUsage::ColorAttachment);
        },
        [](const RgPassContext&) {}));

    // Guard 2: Swapchain cannot be mixed with offscreen ColorAttachment.
    IX_TEST_CHECK(!graph.AddPass(
        "BadMixSwapchain", RgPassType::Graphics,
        [&](RgPassBuilder& b) {
            b.WriteTexture(scHandle, RgTextureUsage::ColorAttachment);
            b.WriteTexture(offHandle, RgTextureUsage::ColorAttachment);
        },
        [](const RgPassContext&) {}));

    // Guard 3: Compute usage cannot be declared in Graphics pass.
    IX_TEST_CHECK(!graph.AddPass(
        "BadComputeInGraphics", RgPassType::Graphics,
        [&](RgPassBuilder& b) {
            b.WriteTexture(offHandle, RgTextureUsage::StorageWriteCompute);
        },
        [](const RgPassContext&) {}));

    // Valid swapchain pass.
    bool ranSwapchainPass = false;
    IX_TEST_CHECK(graph.AddPass(
        "PresentPass", RgPassType::Graphics,
        [&](RgPassBuilder& b) {
            b.WriteTexture(scHandle, RgTextureUsage::ColorAttachment, {}, RhiLoadOp::Clear, {0.1f, 0.2f, 0.3f, 1.0f});
        },
        [ptr = &ranSwapchainPass](const RgPassContext&) {
            *ptr = true;
        }));

    IX_TEST_CHECK(graph.Compile());
    const RgCompiledPassInfo* presentInfo = FindPassInfo(graph.GetCompiledPasses(), "PresentPass");
    IX_TEST_CHECK(presentInfo != nullptr && presentInfo->usesSwapchain && !presentInfo->culled);
    IX_TEST_CHECK(presentInfo->colorStoreOps[0] == RhiStoreOp::Store);

    IRhiCommandList* cmd = device->BeginCommandList();
    IX_TEST_CHECK(cmd != nullptr);
    IX_TEST_CHECK(graph.Execute(*cmd, 0U));
    IX_TEST_CHECK(cmd->End());
    IX_TEST_CHECK(ranSwapchainPass);

    // Guard 4: Stale handle from previous generation must be rejected after Reset().
    graph.Reset();
    IX_TEST_CHECK(!graph.AddPass(
        "StaleHandlePass", RgPassType::Graphics,
        [&](RgPassBuilder& b) {
            b.WriteTexture(offHandle, RgTextureUsage::ColorAttachment);
        },
        [](const RgPassContext&) {}));

    // GPU timings on NullRhiDevice (supportsTimestampQueries == false) must degrade safely.
    graph.EnableGpuTimestamps(true);
    std::vector<RgPassTiming> timings;
    IX_TEST_CHECK(!graph.CollectGpuTimings(0U, timings));
    IX_TEST_CHECK(timings.empty());

    graph.Shutdown();
    swapchain.reset();
    IX_TEST_CHECK(!device->GetResourceStats().HasLeaks());
}

class BarrierSpyCommandList final : public IRhiCommandList {
public:
    struct CapturedBufferBarrier {
        std::string      passName{};
        RhiBufferBarrier barrier{};
    };
    struct CapturedTextureBarrier {
        std::string       passName{};
        RhiTextureBarrier barrier{};
    };

    explicit BarrierSpyCommandList(IRhiCommandList& inner) noexcept : m_inner(inner) {}

    bool Begin() noexcept override { return m_inner.Begin(); }
    bool End() noexcept override { return m_inner.End(); }
    void BeginRenderPass(const RhiRenderPassBeginDesc& desc) noexcept override { m_inner.BeginRenderPass(desc); }
    void EndRenderPass() noexcept override { m_inner.EndRenderPass(); }
    void SetViewport(const RhiViewport& viewport) noexcept override { m_inner.SetViewport(viewport); }
    void SetScissor(const RhiRect2D& scissor) noexcept override { m_inner.SetScissor(scissor); }
    void BindPipeline(RhiPipelineHandle pipeline) noexcept override { m_inner.BindPipeline(pipeline); }
    bool BindDescriptorSet(u32 setIndex, RhiPipelineHandle pipeline, RhiDescriptorSetHandle set) noexcept override {
        return m_inner.BindDescriptorSet(setIndex, pipeline, set);
    }
    bool PushConstants(RhiPipelineHandle pipeline, RhiShaderStageFlags stages, u32 offset, u32 size, const void* data) noexcept override {
        return m_inner.PushConstants(pipeline, stages, offset, size, data);
    }
    void BindVertexBuffer(u32 binding, RhiBufferHandle buffer, usize offsetBytes) noexcept override {
        m_inner.BindVertexBuffer(binding, buffer, offsetBytes);
    }
    void BindIndexBuffer(RhiBufferHandle buffer, usize offsetBytes, bool useU16) noexcept override {
        m_inner.BindIndexBuffer(buffer, offsetBytes, useU16);
    }
    void Draw(u32 vertexCount, u32 instanceCount, u32 firstVertex, u32 firstInstance) noexcept override {
        m_inner.Draw(vertexCount, instanceCount, firstVertex, firstInstance);
    }
    void DrawIndexed(u32 indexCount, u32 instanceCount, u32 firstIndex, i32 vertexOffset, u32 firstInstance) noexcept override {
        m_inner.DrawIndexed(indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
    }
    void DrawMeshTasks(u32 groupCountX, u32 groupCountY, u32 groupCountZ) noexcept override {
        m_inner.DrawMeshTasks(groupCountX, groupCountY, groupCountZ);
    }
    void DrawIndexedIndirect(RhiBufferHandle indirectBuffer, usize offsetBytes, u32 drawCount, u32 strideBytes) noexcept override {
        m_inner.DrawIndexedIndirect(indirectBuffer, offsetBytes, drawCount, strideBytes);
    }
    void DrawIndexedIndirectCount(RhiBufferHandle indirectBuffer, usize offsetBytes, RhiBufferHandle countBuffer,
                                  usize countBufferOffsetBytes, u32 maxDrawCount, u32 strideBytes) noexcept override {
        m_inner.DrawIndexedIndirectCount(indirectBuffer, offsetBytes, countBuffer, countBufferOffsetBytes, maxDrawCount, strideBytes);
    }
    void DrawMeshTasksIndirect(RhiBufferHandle indirectBuffer, usize offsetBytes, u32 drawCount, u32 strideBytes) noexcept override {
        m_inner.DrawMeshTasksIndirect(indirectBuffer, offsetBytes, drawCount, strideBytes);
    }
    void DrawMeshTasksIndirectCount(RhiBufferHandle indirectBuffer, usize offsetBytes, RhiBufferHandle countBuffer,
                                    usize countBufferOffsetBytes, u32 maxDrawCount, u32 strideBytes) noexcept override {
        m_inner.DrawMeshTasksIndirectCount(indirectBuffer, offsetBytes, countBuffer, countBufferOffsetBytes, maxDrawCount, strideBytes);
    }
    void SetDepthBias(f32 constantFactor, f32 clamp, f32 slopeFactor) noexcept override {
        m_inner.SetDepthBias(constantFactor, clamp, slopeFactor);
    }
    bool BindComputePipeline(RhiPipelineHandle pipeline) noexcept override { return m_inner.BindComputePipeline(pipeline); }
    bool BindComputeDescriptorSet(u32 setIndex, RhiPipelineHandle pipeline, RhiDescriptorSetHandle set) noexcept override {
        return m_inner.BindComputeDescriptorSet(setIndex, pipeline, set);
    }
    bool Dispatch(u32 groupCountX, u32 groupCountY, u32 groupCountZ) noexcept override {
        return m_inner.Dispatch(groupCountX, groupCountY, groupCountZ);
    }
    bool BufferBarrier(std::span<const RhiBufferBarrier> barriers) noexcept override {
        for (const RhiBufferBarrier& b : barriers) {
            bufferBarriers.push_back(CapturedBufferBarrier{m_currentLabel, b});
        }
        return m_inner.BufferBarrier(barriers);
    }
    bool TextureBarrier(std::span<const RhiTextureBarrier> barriers) noexcept override {
        for (const RhiTextureBarrier& b : barriers) {
            textureBarriers.push_back(CapturedTextureBarrier{m_currentLabel, b});
        }
        return m_inner.TextureBarrier(barriers);
    }
    bool FillBuffer(RhiBufferHandle buffer, usize offsetBytes, usize sizeBytes, u32 value) noexcept override {
        return m_inner.FillBuffer(buffer, offsetBytes, sizeBytes, value);
    }
    bool CopyBuffer(RhiBufferHandle src, usize srcOffset, RhiBufferHandle dst, usize dstOffset, usize sizeBytes) noexcept override {
        return m_inner.CopyBuffer(src, srcOffset, dst, dstOffset, sizeBytes);
    }
    bool ResetQueryPool(RhiQueryPoolHandle pool, u32 firstQuery, u32 queryCount) noexcept override {
        return m_inner.ResetQueryPool(pool, firstQuery, queryCount);
    }
    bool WriteTimestamp(RhiQueryPoolHandle pool, u32 queryIndex, RhiPipelineStageFlags stage) noexcept override {
        return m_inner.WriteTimestamp(pool, queryIndex, stage);
    }
    void BeginDebugLabel(const char* name, f32 r, f32 g, f32 b, f32 a) noexcept override {
        m_currentLabel = (name != nullptr) ? name : "";
        m_inner.BeginDebugLabel(name, r, g, b, a);
    }
    void EndDebugLabel() noexcept override {
        m_currentLabel.clear();
        m_inner.EndDebugLabel();
    }

    std::vector<CapturedBufferBarrier>  bufferBarriers{};
    std::vector<CapturedTextureBarrier> textureBarriers{};

private:
    IRhiCommandList& m_inner;
    std::string      m_currentLabel{};
};

void TestGpuDrivenAndHiZBarriers() {
    auto device = CreateNullDevice();
    IX_TEST_CHECK(device != nullptr);

    const RhiTextureDesc hizDesc{
        64U, 64U, 4U, RhiFormat::R32_FLOAT,
        RhiTextureUsage::Sampled | RhiTextureUsage::Storage,
        "ImportedHiZ"
    };
    const RhiTextureHandle hizPhysical = device->CreateTexture(hizDesc);
    IX_TEST_CHECK(hizPhysical.IsValid());

    {
        RenderGraph graph(*device);
        const RgBufferHandle countBuf = graph.CreateBuffer("DrawCountBuf", RhiBufferDesc{
            16U, RhiBufferUsage::None, RhiMemoryUsage::GpuOnly, "DrawCountBuf"
        });
        const RgBufferHandle indirectBuf = graph.CreateBuffer("IndirectCmdBuf", RhiBufferDesc{
            256U, RhiBufferUsage::None, RhiMemoryUsage::GpuOnly, "IndirectCmdBuf"
        });
        const RgBufferHandle visibleBuf = graph.CreateBuffer("VisibleInstancesBuf", RhiBufferDesc{
            1024U, RhiBufferUsage::None, RhiMemoryUsage::GpuOnly, "VisibleInstancesBuf"
        });
        const RgTextureHandle depthTex = graph.CreateTexture("SceneDepth", RhiTextureDesc{
            64U, 64U, 1U, RhiFormat::D32_FLOAT, RhiTextureUsage::None, "SceneDepth"
        });
        const RgTextureHandle hizTex = graph.ImportTexture("HiZPyramid", hizPhysical, hizDesc,
                                                           RhiTextureLayout::Undefined,
                                                           RhiTextureLayout::ShaderReadOnly);

        // 1. Validation rejections for incompatible pass types / read-write directions
        IX_TEST_CHECK(!graph.AddPass(
            "BadIndirectInCompute", RgPassType::Compute,
            [&](RgPassBuilder& b) { b.ReadBuffer(indirectBuf, RgBufferUsage::IndirectRead); },
            [](const RgPassContext&) {}));
        IX_TEST_CHECK(!graph.AddPass(
            "BadIndirectInTransfer", RgPassType::Transfer,
            [&](RgPassBuilder& b) { b.ReadBuffer(indirectBuf, RgBufferUsage::IndirectRead); },
            [](const RgPassContext&) {}));
        IX_TEST_CHECK(!graph.AddPass(
            "BadIndirectWriteInGraphics", RgPassType::Graphics,
            [&](RgPassBuilder& b) { b.WriteBuffer(indirectBuf, RgBufferUsage::IndirectRead); },
            [](const RgPassContext&) {}));
        IX_TEST_CHECK(!graph.AddPass(
            "BadStorageVertexInCompute", RgPassType::Compute,
            [&](RgPassBuilder& b) { b.ReadBuffer(visibleBuf, RgBufferUsage::StorageReadVertex); },
            [](const RgPassContext&) {}));
        IX_TEST_CHECK(!graph.AddPass(
            "BadTransferWriteInGraphics", RgPassType::Graphics,
            [&](RgPassBuilder& b) { b.WriteBuffer(countBuf, RgBufferUsage::TransferWrite); },
            [](const RgPassContext&) {}));
        IX_TEST_CHECK(!graph.AddPass(
            "BadTransferReadInGraphics", RgPassType::Graphics,
            [&](RgPassBuilder& b) { b.ReadBuffer(countBuf, RgBufferUsage::TransferRead); },
            [](const RgPassContext&) {}));

        // 2. 4-pass GPU-driven + Hi-Z pipeline
        std::array<u32, 4> execSeq{};
        u32 execPos = 0U;

        struct SeqData {
            u32* seq;
            u32* pos;
            u32  id;
        };

        // Pass 0: ResetCounts (Transfer, WriteBuffer TransferWrite)
        IX_TEST_CHECK(graph.AddPass<SeqData>(
            "ResetCounts", RgPassType::Transfer,
            [&](RgPassBuilder& b, SeqData& d) {
                d = SeqData{execSeq.data(), &execPos, 0U};
                IX_TEST_CHECK(b.WriteBuffer(countBuf, RgBufferUsage::TransferWrite));
            },
            [](const SeqData& d, const RgPassContext&) {
                d.seq[(*d.pos)++] = d.id;
            }));

        // Pass 1: GpuCull (Compute, Read/Write countBuf, Write indirectBuf + visibleBuf)
        IX_TEST_CHECK(graph.AddPass<SeqData>(
            "GpuCull", RgPassType::Compute,
            [&](RgPassBuilder& b, SeqData& d) {
                d = SeqData{execSeq.data(), &execPos, 1U};
                IX_TEST_CHECK(b.WriteBuffer(countBuf, RgBufferUsage::StorageReadWriteCompute));
                IX_TEST_CHECK(b.WriteBuffer(indirectBuf, RgBufferUsage::StorageWriteCompute));
                IX_TEST_CHECK(b.WriteBuffer(visibleBuf, RgBufferUsage::StorageWriteCompute));
            },
            [](const SeqData& d, const RgPassContext&) {
                d.seq[(*d.pos)++] = d.id;
            }));

        // Pass 2: ZPrepass (Graphics, IndirectRead + StorageReadVertex + DepthAttachment)
        IX_TEST_CHECK(graph.AddPass<SeqData>(
            "ZPrepass", RgPassType::Graphics,
            [&](RgPassBuilder& b, SeqData& d) {
                d = SeqData{execSeq.data(), &execPos, 2U};
                IX_TEST_CHECK(b.ReadBuffer(countBuf, RgBufferUsage::IndirectRead));
                IX_TEST_CHECK(b.ReadBuffer(indirectBuf, RgBufferUsage::IndirectRead));
                IX_TEST_CHECK(b.ReadBuffer(visibleBuf, RgBufferUsage::StorageReadVertex));
                IX_TEST_CHECK(b.WriteTexture(depthTex, RgTextureUsage::DepthAttachment));
            },
            [](const SeqData& d, const RgPassContext&) {
                d.seq[(*d.pos)++] = d.id;
            }));

        // Pass 3: HiZBuild (Compute, ReadTexture Depth as SampledCompute, WriteTexture R32_FLOAT as StorageWriteCompute)
        IX_TEST_CHECK(graph.AddPass<SeqData>(
            "HiZBuild", RgPassType::Compute,
            [&](RgPassBuilder& b, SeqData& d) {
                d = SeqData{execSeq.data(), &execPos, 3U};
                IX_TEST_CHECK(b.ReadTexture(depthTex, RgTextureUsage::SampledCompute));
                IX_TEST_CHECK(b.WriteTexture(hizTex, RgTextureUsage::StorageWriteCompute));
            },
            [](const SeqData& d, const RgPassContext&) {
                d.seq[(*d.pos)++] = d.id;
            }));

        IX_TEST_CHECK(graph.Compile());
        const RgCompiledStats& stats = graph.GetCompiledStats();
        IX_TEST_CHECK(stats.totalPasses == 4U);
        IX_TEST_CHECK(stats.executedPasses == 4U);
        IX_TEST_CHECK(stats.culledPasses == 0U);

        const auto infos = graph.GetCompiledPasses();
        const RgCompiledPassInfo* pReset = FindPassInfo(infos, "ResetCounts");
        const RgCompiledPassInfo* pCull  = FindPassInfo(infos, "GpuCull");
        const RgCompiledPassInfo* pZPre  = FindPassInfo(infos, "ZPrepass");
        const RgCompiledPassInfo* pHiZ   = FindPassInfo(infos, "HiZBuild");
        IX_TEST_CHECK(pReset != nullptr && !pReset->culled && pReset->executionOrder == 0U);
        IX_TEST_CHECK(pCull != nullptr && !pCull->culled && pCull->executionOrder == 1U);
        IX_TEST_CHECK(pZPre != nullptr && !pZPre->culled && pZPre->executionOrder == 2U);
        IX_TEST_CHECK(pHiZ != nullptr && !pHiZ->culled && pHiZ->executionOrder == 3U);

        IRhiCommandList* rawCmd = device->BeginCommandList();
        IX_TEST_CHECK(rawCmd != nullptr);
        BarrierSpyCommandList spy(*rawCmd);
        IX_TEST_CHECK(graph.Execute(spy, 0U));
        IX_TEST_CHECK(rawCmd->End());
        IX_TEST_CHECK(device->SubmitCommandList(rawCmd, nullptr, 0U));

        IX_TEST_CHECK(execPos == 4U);
        IX_TEST_CHECK(execSeq[0] == 0U && execSeq[1] == 1U && execSeq[2] == 2U && execSeq[3] == 3U);

        // Verify exact synthesized barriers:
        // - Transfer/TransferWrite -> ComputeShader before GpuCull
        // - ComputeShader/ShaderWrite -> DrawIndirect/IndirectCommandRead & VertexShader/ShaderRead before ZPrepass
        // - DepthStencilAttachment -> DepthStencilReadOnly (ComputeShader/ShaderRead) before HiZBuild
        bool sawTransferToCompute   = false;
        bool sawComputeToIndirect   = false;
        bool sawComputeToVertexRead = false;
        for (const auto& cb : spy.bufferBarriers) {
            if (cb.passName == "GpuCull" &&
                cb.barrier.srcStage == RhiPipelineStageFlags::Transfer &&
                cb.barrier.srcAccess == RhiAccessFlags::TransferWrite &&
                cb.barrier.dstStage == RhiPipelineStageFlags::ComputeShader &&
                HasFlag(cb.barrier.dstAccess, RhiAccessFlags::ShaderRead) &&
                HasFlag(cb.barrier.dstAccess, RhiAccessFlags::ShaderWrite)) {
                sawTransferToCompute = true;
            }
            if (cb.passName == "ZPrepass" &&
                cb.barrier.srcStage == RhiPipelineStageFlags::ComputeShader &&
                cb.barrier.srcAccess == RhiAccessFlags::ShaderWrite &&
                cb.barrier.dstStage == RhiPipelineStageFlags::DrawIndirect &&
                cb.barrier.dstAccess == RhiAccessFlags::IndirectCommandRead) {
                sawComputeToIndirect = true;
            }
            if (cb.passName == "ZPrepass" &&
                cb.barrier.srcStage == RhiPipelineStageFlags::ComputeShader &&
                cb.barrier.srcAccess == RhiAccessFlags::ShaderWrite &&
                cb.barrier.dstStage == RhiPipelineStageFlags::VertexShader &&
                cb.barrier.dstAccess == RhiAccessFlags::ShaderRead) {
                sawComputeToVertexRead = true;
            }
        }
        IX_TEST_CHECK(sawTransferToCompute);
        IX_TEST_CHECK(sawComputeToIndirect);
        IX_TEST_CHECK(sawComputeToVertexRead);

        bool sawDepthToComputeReadOnly = false;
        for (const auto& ct : spy.textureBarriers) {
            if (ct.passName == "HiZBuild" &&
                ct.barrier.oldLayout == RhiTextureLayout::DepthStencilAttachment &&
                ct.barrier.newLayout == RhiTextureLayout::DepthStencilReadOnly &&
                ct.barrier.dstStage == RhiPipelineStageFlags::ComputeShader &&
                ct.barrier.dstAccess == RhiAccessFlags::ShaderRead) {
                sawDepthToComputeReadOnly = true;
            }
        }
        IX_TEST_CHECK(sawDepthToComputeReadOnly);

        // 3. Also verify TransferWrite and TransferRead are valid inside Compute passes (e.g., FillBuffer + telemetry readback)
        graph.Reset();
        const RgBufferHandle computeTransferBuf = graph.CreateBuffer("ComputeTransferBuf", RhiBufferDesc{
            64U, RhiBufferUsage::None, RhiMemoryUsage::GpuOnly, "ComputeTransferBuf"
        });
        bool ranComputeFill = false;
        bool ranComputeRead = false;
        IX_TEST_CHECK(graph.AddPass(
            "ComputeFillPass", RgPassType::Compute,
            [&](RgPassBuilder& b) {
                IX_TEST_CHECK(b.WriteBuffer(computeTransferBuf, RgBufferUsage::TransferWrite));
            },
            [ptr = &ranComputeFill](const RgPassContext&) { *ptr = true; }));
        IX_TEST_CHECK(graph.AddPass(
            "ComputeTelemetryRead", RgPassType::Compute,
            [&](RgPassBuilder& b) {
                IX_TEST_CHECK(b.ReadBuffer(computeTransferBuf, RgBufferUsage::TransferRead));
                b.SetSideEffect(true);
            },
            [ptr = &ranComputeRead](const RgPassContext&) { *ptr = true; }));
        IX_TEST_CHECK(graph.Compile());
        IX_TEST_CHECK(graph.GetCompiledStats().executedPasses == 2U);

        rawCmd = device->BeginCommandList();
        IX_TEST_CHECK(rawCmd != nullptr);
        IX_TEST_CHECK(graph.Execute(*rawCmd, 1U));
        IX_TEST_CHECK(rawCmd->End());
        IX_TEST_CHECK(device->SubmitCommandList(rawCmd, nullptr, 0U));
        IX_TEST_CHECK(ranComputeFill && ranComputeRead);

        graph.Shutdown();
    }

    device->DestroyTexture(hizPhysical);
    const RhiResourceStats stats = device->GetResourceStats();
    IX_TEST_CHECK(!stats.HasLeaks());
    IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion RenderGraph (NullRHI / CPU) test suite...");

    TestAbiLayout();
    TestTopologicalSortAndCycleDetection();
    TestDeadPassCullingAndSideEffects();
    TestTbdrLoadStoreOpInference();
    TestBarrierSynthesisAndEpilogue();
    TestIntraFrameAliasingAndEviction();
    TestLinearAllocatorAndStrictMemoryBudget();
    TestImportedSwapchainAndBuilderGuards();
    TestGpuDrivenAndHiZBarriers();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL RENDERGRAPH TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "RENDERGRAPH TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}
