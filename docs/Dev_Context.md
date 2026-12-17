# Ixion Engine — Developer & Architecture Context

> **Propósito:** Documento de referencia rápida del estado actual, contratos de arquitectura, grafo de compilación y reglas de ingeniería de Ixion Engine.  
> **Último hito cerrado:** Phase 1 Complete — Mes 6: Editor ImGui, Play/Stop, Asset Baker (BC7/ASTC + `.pak`/`mmap`) y Export Pipeline (`v0.0.5-phase1-complete`).  
> **Licencia:** Apache 2.0 (`LICENSE`, `NOTICE.txt`).

---

## 1. Visión del Producto y Axiomas Inmutables

Ixion Engine es una **librería/framework C++20 *embedded-first*** con un editor visual precompilado (Windows P1, Linux secundario), orientada a simulación de maquinaria pesada, gemelos digitales, teleoperación y HMI industrial.

Reglas de cumplimiento obligatorio (ver `docs/decisions/ADR-001.txt` .. `ADR-013.txt`):

1. **Dependencias del entorno (ADR-010):** El desarrollo y exportación nativa (Win→Win, Linux→Linux) requiere únicamente un toolchain C++ (Visual Studio 2022 en Windows / GCC-Clang en Linux). **Docker es dependencia condicional exclusiva para *cross-compile* a embebido ARM/Linux.** Ixion no depende de WSL2.
2. **Modelo de 3 Tiers en runtime (ADR-004):**
   * **Tier 0:** Embebido restringido / HMI 2.5D (ej. CrossControl V710, ARM i.MX8/Vivante, GLES 3.1, presupuesto estricto de RAM, `maxTextureDimension = 512`).
   * **Tier 1:** Embebido/Industrial Vulkan completo (ej. NVIDIA Jetson Orin ARM64/TBDR, CrossControl X1200 x86_64/IMR, `maxTextureDimension = 1024`, CSM 2 cascadas).
   * **Tier 2:** Workstation de desarrollo con GPU discreta (`maxTextureDimension = 4096`, CSM 4 cascadas).
   * El tier se detecta automáticamente en runtime (sondeo real de `GpuCapabilities` desde el RHI) y puede forzarse por CLI (`--tier=0|1|2`) o archivo (`--config=ixion.cfg` / auto-descubrimiento en paquete exportado).
3. **Pipeline gráfico pragmático (ADR-005, ADR-006):** Rasterización tradicional (*vertex → fragment*) con Clustered Forward+ (TBDR-ready) y, en Phase 2, *meshlets*, LODs y *culling* GPU-driven (`buffer_device_address` + `draw_indirect_count`) como ruta primaria universal. *Mesh shaders* solo como aceleración oportunista. RHI dual-backend: Vulkan 1.2/1.3 primario; GLES 3.1 acotado como hito tardío.
4. **Frontera de módulos de usuario (ADR-013):** Toda lógica de usuario se escribe como módulos implementando `IUserModule` cargados por `ModuleHost`. **El estado persistente vive siempre del lado del motor (`EngineContext` / `Scene`), nunca en variables miembro o globales del módulo.** v0.1.0 implementa Play/Stop (snapshot inmutable → ejecución en ventana aparte de `IxionRuntime` → restauración exacta al detener); el *hot-reload* dinámico queda para v0.2.0+ (Política A) y v0.3.0+ (Política B aspiracional).
5. **Aislamiento e higiene de IP/Licencias (ADR-001, ADR-003, ADR-011):** El código exploratorio vive únicamente en `experiments/`. Cero artefactos propietarios de terceros. Prohibido incorporar dependencias GPLv2-only; toda librería externa se registra en `NOTICE.txt`.

---

## 2. Política de Dependencias y Footprint

Para soportar procesadores embebidos con recursos acotados y compilación cruzada *offline* en Docker:

* **Vendoring explícito en `third_party/`:** Sin descargas en red durante el *build* (`FetchContent` queda descartado en el núcleo del motor).
* **Cero dependencias externas en `Core`:** Logger propio sin asignaciones en *heap* (`Core/src/Log.cpp`) con recorte por nivel en compilación (`IX_MIN_LOG_LEVEL`), allocators deterministas y `MappedFile` sobre APIs nativas Win32/POSIX ocultas en `.cpp`.
* **Compilación condicional y recorte en linker:**
  * `IXION_HEADLESS_ONLY=ON` excluye completamente SDL3, Vulkan, `shaderc`, `Editor/` (`Dear ImGui`) y `Tools/AssetBaker/` (`bc7enc_rdo`, `astcenc`), compilando `NullWindow` y `NullRHI`.
  * `IXION_ENABLE_VULKAN=OFF` desactiva el backend Vulkan en `Ixion::RHI`.
  * `IXION_ENABLE_SHADER_COMPILER=OFF` excluye `Tools/ShaderCompiler` (`shaderc_combined`).
  * `IXION_BUILD_EDITOR=OFF` excluye `Editor/` y `third_party/imgui/`.
  * `IXION_BUILD_ASSET_BAKER=OFF` excluye `Tools/AssetBaker/`, `third_party/bc7enc_rdo/` y `third_party/astcenc/`.
  * **Cero transcodificador en `IxionRuntime`:** Las texturas se comprimen offline por target (`BC7` x64 / `ASTC` ARM64) en `Tools/AssetBaker`; `IxionRuntime` mapea `.pak` vía `mmap` (*zero-copy*) y entrega bloques nativos a la GPU con *mip-skip* por tier.
  * En `Release` se aplican `/Gy`, `/OPT:REF`, `/OPT:ICF` (MSVC) y `-ffunction-sections -fdata-sections -Wl,--gc-sections` (GCC/Clang).
* **Higiene hacia Post-v0.1.0 (`docs/roadmap_post_v0.1.0.md`):**
  * Mantener las cabeceras deterministas de `Core` libres de APIs de SO para facilitar la futura extracción de `Ixion::EdgeMicro` (RTOS/MCU).
  * Mantener `Ixion::RHI` agnóstico a 2D/3D y `Ixion::Engine` desacoplado de `Platform` y `RHI` para que `Ixion::Render2D` / `Ixion::HMI` (v0.2.0) y `Ixion::Render` (3D) convivan como clientes hermanos sobre el mismo RHI.

---

## 3. Grafo Actual de Targets CMake y Directorios

Estándar global: **C++20**, warnings estrictos (`/W4 /permissive-` en MSVC; `-Wall -Wextra -Wpedantic` en GCC/Clang).

```text
ixion/
├── CMakeLists.txt           # Raíz: IxionBuildOptions, IXION_BUILD_TESTS, IXION_HEADLESS_ONLY,
│                            #       IXION_ENABLE_VULKAN, IXION_ENABLE_SHADER_COMPILER,
│                            #       IXION_BUILD_EDITOR, IXION_BUILD_ASSET_BAKER
├── cmake/                   # toolchain-aarch64-linux-gnu.cmake
├── third_party/
│   ├── glm/                 # Ixion::GLM (SYSTEM INTERFACE, v1.0.3, MIT)
│   ├── entt/                # Ixion::EnTT (SYSTEM INTERFACE, single-header, MIT)
│   ├── vma/                 # Ixion::VMA (SYSTEM INTERFACE, vk_mem_alloc.h, MIT)
│   ├── stb/                 # Ixion::STB (SYSTEM INTERFACE, stb_image.h, MIT/PD)
│   ├── cgltf/               # Ixion::CGLTF (SYSTEM INTERFACE, cgltf.h, MIT)
│   ├── sdl3/                # SDL3::SDL3-static (v3.5.0, zlib, subsistemas recortados, omitido si HEADLESS_ONLY)
│   ├── imgui/               # Ixion::ImGui (docking 1.93.2 WIP, MIT — solo Editor)
│   ├── bc7enc_rdo/          # Ixion::Bc7Enc (MIT/Unlicense — solo Tools/AssetBaker)
│   └── astcenc/             # astcenc estático (Apache 2.0 — solo Tools/AssetBaker)
├── Core/                    # Ixion::Core (PUBLIC: Ixion::GLM)
│   └── include/ixion/core/  # Types, Log, Assert, Allocator, MemoryBudget, Linear/Stack/PoolAllocator,
│                            # MappedFile (mmap Win32/POSIX), MathTypes, MathUtils, Transform, AABB,
│                            # Capabilities (GpuCapabilities + TierPolicy extendido), SpscRingBuffer
├── Platform/                # Ixion::Platform (PUBLIC: Ixion::Core; PRIVATE: SDL3 si !HEADLESS_ONLY)
│   └── include/ixion/platform/ # PlatformTypes (WSI-HAL + NativeWindowHandle), Input (teclado completo/scroll/UTF-8),
│                               # Window (CreatePlatformWindow, DPI, TextInput), Process (PlatformProcess + ExePath)
├── RHI/                     # Ixion::RHI (PUBLIC: Ixion::Core, Ixion::Platform; PRIVATE: Vulkan::Vulkan, Ixion::VMA si Vulkan ON)
│   ├── include/ixion/rhi/   # RhiTypes (handles 8 B, Compute, Barreras, Offscreen MRT/Depth, Cube/2DArray,
│   │                        # RGBA16F/R16G16F/BC7/ASTC, StorageImage, Bindless, ShadowCompare, AlphaBlend,
│   │                        # Wireframe, Timestamps), IRhiDevice (+UploadTextureMipData), IRhiSwapchain,
│   │                        # IRhiCommandList (+BeginDebugLabel/EndDebugLabel)
│   └── src/                 # HandlePool, RhiFactory, Null/NullRhiDevice, Vulkan/{VulkanMemory,VulkanHelpers,
│                            # VulkanDevice,VulkanSwapchain,VulkanCommandList}
├── Engine/                  # Ixion::Engine (PUBLIC: Ixion::Core, Ixion::EnTT; PRIVATE: Ixion::STB, Ixion::CGLTF)
│   │                        # [NUNCA enlaza Platform, RHI, ImGui ni AssetBaker]
│   ├── include/ixion/engine/ # Scene, MeshData (Vertex3D/ImageData/HdrImageData/Cube/Sphere/Plane), MeshComponent,
│   │                         # AssetLoader (STB/HDR + LoadGltfScene multi-mesh/.glb/tangentes), Camera (Frustum + Controller),
│   │                         # Material (std140 + AO + sky HDR), Light (GpuLightData 64 B), SceneSerializer (.ixscene + materiales),
│   │                         # ScenePicking (OBB ray-pick + ResolvePrimarySceneCamera), PakFormat/PakArchive (mmap zero-copy)
│   └── Render/              # Ixion::Render (PUBLIC: Ixion::Engine, Ixion::RHI; compilable con NullRHI en ARM64)
│       ├── include/ixion/render/ # RenderGraphTypes, TransientResourcePool, RenderGraph, ClusteredLightSystem,
│       │                         # BindlessMaterialRegistry, IblBuilder, ShadowMapPass, ForwardPlusPass,
│       │                         # PostProcessPass, ForwardPlusRenderer (RenderToSwapchain/RenderToTexture/Pak)
│       └── Shaders/         # IxionRenderShaders (16 shaders SPIR-V 1.6 --target-env=vulkan1.3)
├── Editor/                  # [Solo si IXION_BUILD_EDITOR AND NOT IXION_HEADLESS_ONLY; cero vk*/SDL3/Win32]
│   ├── Ixion::EditorCore    # ProjectManifest (.ixproj), ModuleAuditor, PlaySessionController (ADR-013), ExportPipeline (ADR-010)
│   ├── Ixion::EditorUI      # ImGuiPlatformBridge, ImGuiRhiRenderer (sobre Ixion::RHI), IxionEditorShaders (imgui.{vert,frag})
│   └── IxionEditor          # Aplicación docking (Project Wizard, Module Manager, Hierarchy contextual, Inspector PBR live,
│                            # Viewport dual Scene/Runtime + picking + wireframe, Play/Stop, Export Project, GPU Profiler)
├── ModuleHost/              # Ixion::ModuleHost (PUBLIC: Ixion::Engine, Ixion::Platform, Ixion::RHI)
│   └── include/ixion/modulehost/ # EngineContext, IUserModule (API v1), ModuleHost
├── Runtime/                 # IxionRuntime (PRIVATE: Ixion::ModuleHost, Ixion::SampleModule; +Ixion::Render solo si Vulkan && !Headless)
│                            # [NUNCA enlaza ImGui, Editor ni AssetBaker; soporta --headless, --tier, --config, --scene, --pak y auto-descubrimiento]
├── Tools/
│   ├── ShaderCompiler/      # Ixion::ShaderCompiler + IxionShaderTool (opcional, PRIVATE: Vulkan::shaderc_combined)
│   └── AssetBaker/          # Ixion::AssetBakerLib + IxionAssetBaker (opcional, PRIVATE: Ixion::Bc7Enc, astcenc)
├── Testing/                 # 27 suites CTest en Win / 18 en ARM64 Headless + Samples/IxionSampleModule
│                            # + Shaders + Manual/{Platform,RhiVulkan,RhiTriangle,RhiMesh3D,ForwardPlus,ImGui}Sandbox
│                            # + validate-windows.bat, validate-arm64.bat, build-and-validate.bat
├── docker/arm64/            # Dockerfile (debian:bookworm-slim + GCC 12.2 aarch64 + CMake + Ninja + file)
├── docs/                    # dev-log.md, Dev_Context.md, roadmap_post_v0.1.0.md, captures/, decisions/ADR-001..013.txt
└── experiments/             # Código desechable de Fase 0 (01-triangle, 02-textured-cube, 03-cross-compile-hello)