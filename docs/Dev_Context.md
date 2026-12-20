# Ixion Engine — Developer & Architecture Context

> **Propósito:** Documento de referencia rápida del estado actual, contratos de arquitectura, grafo de compilación y reglas de ingeniería de Ixion Engine.  
> **Último hito cerrado:** Phase 2 — Mes 8: GPU-Driven Culling (`DrawIndexedIndirectCount`), Pirámide Hi-Z *Two-Phase*, *Freeze Culling Camera*, `VK_EXT_mesh_shader` Indirecto y Escena Industrial `2,048+` (`v0.0.7-month8-gpu-driven-hiz`).  
> **Licencia:** Apache 2.0 (`LICENSE`, `NOTICE.txt`).

---

## 1. Visión del Producto y Axiomas Inmutables

Ixion Engine es una **librería/framework C++20 *embedded-first*** con un editor visual precompilado (Windows P1, Linux secundario), orientada a simulación de maquinaria pesada, gemelos digitales, teleoperación y HMI industrial.

Reglas de cumplimiento obligatorio (ver `docs/decisions/ADR-001.txt` .. `ADR-013.txt`):

1. **Dependencias del entorno (ADR-010):** El desarrollo y exportación nativa (Win→Win, Linux→Linux) requiere únicamente un toolchain C++ (Visual Studio 2022 en Windows / GCC-Clang en Linux). **Docker es dependencia condicional exclusiva para *cross-compile* y validación embebida ARM/Linux.** Ixion no depende de WSL2.
2. **Modelo de 3 Tiers en runtime (ADR-004):**
   * **Tier 0:** Embebido restringido / HMI 2.5D (ej. CrossControl V710, ARM i.MX8/Vivante, GLES 3.1, presupuesto estricto de RAM).
   * **Tier 1:** Embebido/Industrial Vulkan completo (ej. NVIDIA Jetson Orin ARM64/TBDR, Raspberry Pi 5, CrossControl X1200 x86_64/IMR).
   * **Tier 2:** Workstation de desarrollo con GPU discreta.
   * El tier se detecta automáticamente en runtime (incluyendo sondeo real de `GpuCapabilities` desde el RHI) y puede forzarse por CLI (`--tier=0|1|2`) o archivo (`--config=ixion.cfg`).
3. **Pipeline gráfico pragmático (ADR-005, ADR-006):** Rasterización tradicional (*vertex → fragment*) con *meshlets*, LODs discretos y *culling* GPU-driven (`DrawIndexedIndirectCount` + Hi-Z *Two-Phase*, con *fallback* automático a `DrawIndexedIndirect`) como ruta primaria universal. *Mesh shaders* (`VK_EXT_mesh_shader`, directos e indirectos vía `DrawMeshTasksIndirect`) únicamente como aceleración oportunista con *fallback* obligatorio en hardware o tiers sin soporte. RHI dual-backend: Vulkan 1.2/1.3 primario; GLES 3.1 acotado como hito tardío.
4. **Frontera de módulos de usuario (ADR-013):** Toda lógica de usuario se escribe como módulos implementando `IUserModule` cargados por `ModuleHost`. **El estado persistente vive siempre del lado del motor (`EngineContext` / `Scene`), nunca en variables miembro o globales del módulo.** v0.1.0 implementa Play/Stop (snapshot de escena → ejecución aislada → estado efímero → restauración); el *hot-reload* dinámico queda para v0.2.0+ (Política A) y v0.3.0+ (Política B aspiracional).
5. **Aislamiento e higiene de IP/Licencias (ADR-001, ADR-003, ADR-011):** El código exploratorio vive únicamente en `experiments/`. Cero artefactos propietarios de terceros. Prohibido incorporar dependencias GPLv2-only; toda librería externa se registra en `NOTICE.txt`.

---

## 2. Política de Dependencias y Footprint

Para soportar procesadores embebidos con recursos acotados y compilación cruzada *offline* en Docker:

* **Vendoring explícito en `third_party/`:** Sin descargas en red durante el *build* (`FetchContent` queda descartado en el núcleo del motor).
* **Cero dependencias externas en `Core`:** Logger propio sin asignaciones en *heap* (`Core/src/Log.cpp`) con recorte por nivel en compilación (`IX_MIN_LOG_LEVEL`).
* **Compilación condicional y recorte en linker:**
  * `IXION_HEADLESS_ONLY=ON` excluye SDL3, `Editor/`, `Tools/ShaderCompiler/` y `Tools/AssetBaker/`.
  * `IXION_ENABLE_VULKAN=OFF` desactiva el backend Vulkan en `Ixion::RHI` (compilando `NullWindow` y `NullRHI`).
  * `IXION_ENABLE_VULKAN_HEADLESS=ON` (default `OFF`) habilita opt-in Vulkan *offscreen* sin WSI/SDL3 (`IXION_USE_VULKAN=ON`, `IXION_VULKAN_HEADLESS=1`) para validación Linux `aarch64` y despliegues headless con GPU/Lavapipe.
  * `IXION_BUILD_EDITOR=OFF` excluye `third_party/imgui/` y `Editor/` (nunca enlazados en `IxionRuntime`).
  * `IXION_BUILD_ASSET_BAKER=OFF` excluye `third_party/bc7enc_rdo/`, `third_party/astcenc/` y `Tools/AssetBaker/` (herramientas estrictamente *offline*).
  * `IXION_ENABLE_SHADER_COMPILER=OFF` excluye `Tools/ShaderCompiler` (`shaderc` / *glslang* / *SPIRV-Tools*).
  * `third_party/meshoptimizer/` se enlaza como dependencia estática `PRIVATE` de `Ixion::Engine`; `PakArchive` y `IxionRuntime` no invocan `BuildOptimizedMesh`, permitiendo que `-Wl,--gc-sections` descarte `meshoptimizer` del binario `IxionRuntime` embebido.
  * En `Release` se aplican `/Gy`, `/OPT:REF`, `/OPT:ICF` (MSVC) y `-ffunction-sections -fdata-sections -Wl,--gc-sections` (GCC/Clang).
  * En aplicaciones interactivas (`IxionEditor`, `IxionForwardPlusSandbox`, `IxionRuntime`), las **Validation Layers** están activas por defecto en `Debug` y desactivadas por defecto en `Release` (`NDEBUG`), con overrides `--validation` / `--no-validation`. Todas las suites bajo `Testing/Unit/` mantienen siempre `enableValidation = true`.
* **Higiene hacia Post-v0.1.0 (`docs/roadmap_post_v0.1.0.md`):**
  * Mantener las cabeceras deterministas de `Core` libres de APIs pesadas del SO para la futura extracción de `Ixion::EdgeMicro` (RTOS/MCU).
  * Mantener `Ixion::RHI` agnóstico a 2D/3D y `Ixion::Engine` desacoplado de `Platform` y `RHI` para que `Ixion::Render2D` / `Ixion::HMI` (v0.2.0) y `Render3D` convivan como clientes hermanos sobre el mismo RHI.

---

## 3. Grafo Actual de Targets CMake y Directorios

Estándar global: **C++20**, warnings estrictos (`/W4 /permissive-` en MSVC; `-Wall -Wextra -Wpedantic` en GCC/Clang).

```text
ixion/
├── CMakeLists.txt           # Raíz: IxionBuildOptions, IXION_BUILD_TESTS, IXION_HEADLESS_ONLY,
│                            #       IXION_ENABLE_VULKAN, IXION_ENABLE_VULKAN_HEADLESS, IXION_USE_VULKAN,
│                            #       IXION_ENABLE_SHADER_COMPILER, IXION_BUILD_EDITOR, IXION_BUILD_ASSET_BAKER
├── cmake/                   # toolchain-aarch64-linux-gnu.cmake
├── third_party/
│   ├── glm/                 # Ixion::GLM (SYSTEM INTERFACE, v1.0.3, MIT)
│   ├── entt/                # Ixion::EnTT (SYSTEM INTERFACE, single-header, MIT)
│   ├── vma/                 # Ixion::VMA (SYSTEM INTERFACE, vk_mem_alloc.h, MIT)
│   ├── stb/                 # Ixion::STB (SYSTEM INTERFACE, stb_image.h, MIT/PD)
│   ├── cgltf/               # Ixion::CGLTF (SYSTEM INTERFACE, cgltf.h, MIT)
│   ├── meshoptimizer/       # Ixion::MeshOptimizer (STATIC PRIVATE en Engine, v1.3, MIT, /W0 / -w)
│   ├── sdl3/                # SDL3::SDL3-static (v3.5.0, zlib, subsistemas recortados, omitido si HEADLESS_ONLY)
│   ├── imgui/               # Ixion::ImGui (docking, MIT, solo Editor)
│   ├── bc7enc_rdo/          # Ixion::Bc7Enc (MIT/Unlicense, solo Tools/AssetBaker)
│   └── astcenc/             # astcenc estático (Apache 2.0, solo Tools/AssetBaker)
├── Core/                    # Ixion::Core (PUBLIC: Ixion::GLM)
│   └── include/ixion/core/  # Types, Log, Assert, Allocator, MemoryBudget, Linear/Stack/PoolAllocator,
│                            # MathTypes, MathUtils, Transform, AABB, Capabilities, SpscRingBuffer, MappedFile (mmap)
├── Platform/                # Ixion::Platform (PUBLIC: Ixion::Core; PRIVATE: SDL3 si !HEADLESS_ONLY)
│   └── include/ixion/platform/ # PlatformTypes (WSI-HAL + NativeWindowHandle), Input, Window, Process
├── RHI/                     # Ixion::RHI (PUBLIC: Ixion::Core, Ixion::Platform; PRIVATE: Vulkan::Vulkan, Ixion::VMA si IXION_USE_VULKAN)
│   ├── include/ixion/rhi/   # RhiTypes (R32_FLOAT, mipLevelCount, RhiDrawIndexedIndirectCommand 20 B, RhiDrawMeshTasksIndirectCommand 12 B,
│   │                        # Compute, Bindless, Timestamps, BC7/ASTC, Task/Mesh), IRhiDevice, IRhiSwapchain,
│   │                        # IRhiCommandList (DrawIndexedIndirect[Count], DrawMeshTasksIndirect[Count], DrawMeshTasks, FillBuffer, CopyBuffer)
│   └── src/                 # HandlePool, RhiFactory, Null/NullRhiDevice,
│                            # Vulkan/{VulkanMemory,VulkanHelpers,VulkanDevice,VulkanSwapchain,VulkanCommandList}
├── Engine/                  # Ixion::Engine (PUBLIC: Ixion::Core, Ixion::EnTT; PRIVATE: STB, CGLTF, MeshOptimizer)
│   ├── include/ixion/engine/ # Scene, SceneSerializer (.ixscene), ScenePicking, MeshData (Vertex3D/ImageData/UvSphere),
│   │                         # MeshletData (MeshletDescriptor 64 B std430, MeshLodLevel 24 B), MeshOptimizer,
│   │                         # MeshComponent, AssetLoader, Camera, Material, Light, PakFormat (.pak/.ixmesh v1-v2/.ixtex), PakArchive
│   ├── src/                  # Scene, SceneSerializer, ScenePicking, ThirdPartyAssets, AssetLoader,
│   │                         # MeshOptimizer, Camera, Material, Light, PakArchive
│   └── Render/               # Ixion::Render (PUBLIC: Ixion::Engine, Ixion::RHI; target opcional IxionRenderShaders -> 26 .spv)
│       ├── include/ixion/render/ # RenderGraph (IndirectRead, StorageReadGraphics, TransferRead/Write, Depth->Compute),
│       │                         # TransientResourcePool, ClusteredLightSystem, BindlessMaterialRegistry, IblBuilder,
│       │                         # ShadowMapPass, GpuCullingSystem, HiZPyramidPass, ForwardPlusPass, PostProcessPass,
│       │                         # ForwardPlusRenderer, IndustrialStressScene
│       └── Shaders/              # 26 shaders GLSL 4.60 (--target-env=vulkan1.3): cluster, IBL, CSM, ZPrepass,
│                                 # Forward+ PBR Bindless (6 modos debug), Bloom, Tonemap ACES,
│                                 # meshlet_opportunistic.{task,mesh}, meshlet_depth.mesh,
│                                 # gpu_cull_meshlets.comp, forward_plus_gpu_driven.vert, depth_prepass_gpu_driven.vert,
│                                 # hiz_downsample.comp, meshlet_indirect.{task,mesh}, meshlet_indirect_depth.mesh
├── ModuleHost/              # Ixion::ModuleHost (PUBLIC: Ixion::Engine, Ixion::Platform, Ixion::RHI)
│   └── include/ixion/modulehost/ # EngineContext, IUserModule (API v1), ModuleHost
├── Editor/                  # Ixion::EditorCore + Ixion::EditorUI + IxionEditor (solo IXION_BUILD_EDITOR=ON)
│   └── src/                 # ProjectManifest (.ixproj), ModuleAuditor, ExportPipeline, ImGuiPlatformBridge,
│                            # ImGuiRhiRenderer, EditorApp (Docking, Play/Stop, 5 rutas geometría, Hi-Z Two-Phase,
│                            # Freeze Culling Camera [CULL FROZEN], Industrial Stress 2,048+, GPU Profiler)
├── Runtime/                 # IxionRuntime (PRIVATE: Ixion::ModuleHost, Ixion::SampleModule; + Ixion::Render si IXION_USE_VULKAN)
│                            # Soporta --headless, auto-descubrimiento .pak/.ixscene/ixion.cfg, --offscreen (--shaders=, --output-ppm=),
│                            # --primary-vertex, --gpu-driven, --mesh-shader, --mesh-shader-indirect,
│                            # --hiz, --no-two-phase, --indirect-fallback, --freeze-cull, --meshlet-debug, --lod-debug,
│                            # --force-lod=0..3, --validation / --no-validation
├── Tools/
│   ├── ShaderCompiler/      # Ixion::ShaderCompiler + IxionShaderTool (opcional, PRIVATE: Vulkan::shaderc_combined)
│   └── AssetBaker/          # Ixion::AssetBakerLib + IxionAssetBaker (offline: glTF/--builtin-sphere -> .ixmesh v2 + BC7/ASTC + .pak)
├── Testing/                 # 29 suites CTest en Win / 20 en ARM64 Headless + Samples/IxionSampleModule
│                            # + Manual/{Platform,RhiVulkan,RhiTriangle,RhiMesh3D,ForwardPlus,ImGui}Sandbox
│                            # + validate-windows.bat, validate-arm64.bat, validate-arm64-vulkan.bat, build-and-validate.bat
├── docker/
│   ├── arm64/               # Dockerfile -> ixion/arm64-toolchain:0.1 (bookworm-slim + GCC 12.2 aarch64, Gate NullRHI)
│   └── arm64-vulkan/        # Dockerfile.toolchain (ixion/arm64-vulkan-toolchain:0.1, + libvulkan-dev:arm64)
│                            # Dockerfile.runtime (ixion/arm64-vulkan-runtime:0.2, trixie-slim + Mesa Lavapipe)
├── docs/                    # dev-log.md, Dev_Context.md, roadmap_post_v0.1.0.md, captures/, decisions/ADR-001..013.txt
└── experiments/             # Código desechable de Fase 0 (01-triangle, 02-textured-cube, 03-cross-compile-hello)