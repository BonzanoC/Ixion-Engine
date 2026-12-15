# Ixion Engine — Developer & Architecture Context

> **Propósito:** Documento de referencia rápida del estado actual, contratos de arquitectura, grafo de compilación y reglas de ingeniería de Ixion Engine.  
> **Último hito cerrado:** Mes 3 — RHI Vulkan Parte 1 (`v0.0.2-month3-rhi-vulkan-part1`).  
> **Licencia:** Apache 2.0 (`LICENSE`, `NOTICE.txt`).

---

## 1. Visión del Producto y Axiomas Inmutables

Ixion Engine es una **librería/framework C++20 *embedded-first*** con un editor visual precompilado (Windows P1, Linux secundario), orientada a simulación de maquinaria pesada, gemelos digitales, teleoperación y HMI industrial.

Reglas de cumplimiento obligatorio (ver `docs/decisions/ADR-001.txt` .. `ADR-013.txt`):

1. **Dependencias del entorno (ADR-010):** El desarrollo y exportación nativa (Win→Win, Linux→Linux) requiere únicamente un toolchain C++ (Visual Studio 2022 en Windows / GCC-Clang en Linux). **Docker es dependencia condicional exclusiva para *cross-compile* a embebido ARM/Linux.** Ixion no depende de WSL2.
2. **Modelo de 3 Tiers en runtime (ADR-004):**
   * **Tier 0:** Embebido restringido / HMI 2.5D (ej. CrossControl V710, ARM i.MX8/Vivante, GLES 3.1, presupuesto estricto de RAM).
   * **Tier 1:** Embebido/Industrial Vulkan completo (ej. NVIDIA Jetson Orin ARM64/TBDR, CrossControl X1200 x86_64/IMR).
   * **Tier 2:** Workstation de desarrollo con GPU discreta.
   * El tier se detecta automáticamente en runtime (incluyendo sondeo real de `GpuCapabilities` desde el RHI) y puede forzarse por CLI (`--tier=0|1|2`) o archivo (`--config=ixion.cfg`).
3. **Pipeline gráfico pragmático (ADR-005, ADR-006):** Rasterización tradicional (*vertex → fragment*) con *meshlets*, LODs y *culling* GPU-driven (`buffer_device_address` + `draw_indirect_count`) como ruta primaria universal. *Mesh shaders* solo como aceleración oportunista. RHI dual-backend: Vulkan 1.2/1.3 primario; GLES 3.1 acotado como hito tardío.
4. **Frontera de módulos de usuario (ADR-013):** Toda lógica de usuario se escribe como módulos implementando `IUserModule` cargados por `ModuleHost`. **El estado persistente vive siempre del lado del motor (`EngineContext` / `Scene`), nunca en variables miembro o globales del módulo.** v0.1.0 implementa solo Play/Stop; el *hot-reload* dinámico queda para v0.2.0+ (Política A) y v0.3.0+ (Política B aspiracional).
5. **Aislamiento e higiene de IP/Licencias (ADR-001, ADR-003, ADR-011):** El código exploratorio vive únicamente en `experiments/`. Cero artefactos propietarios de terceros. Prohibido incorporar dependencias GPLv2-only; toda librería externa se registra en `NOTICE.txt`.

---

## 2. Política de Dependencias y Footprint

Para soportar procesadores embebidos con recursos acotados y compilación cruzada *offline* en Docker:

* **Vendoring explícito en `third_party/`:** Sin descargas en red durante el *build* (`FetchContent` queda descartado en el núcleo del motor).
* **Cero dependencias externas en `Core`:** Logger propio sin asignaciones en *heap* (`Core/src/Log.cpp`) con recorte por nivel en compilación (`IX_MIN_LOG_LEVEL`).
* **Compilación condicional y recorte en linker:**
  * `IXION_HEADLESS_ONLY=ON` excluye completamente SDL3, Vulkan y `shaderc` (compilando `NullWindow` y `NullRHI`).
  * `IXION_ENABLE_VULKAN=OFF` desactiva el backend Vulkan en `Ixion::RHI`.
  * `IXION_ENABLE_SHADER_COMPILER=OFF` excluye `Tools/ShaderCompiler` (`shaderc` / *glslang* / *SPIRV-Tools*) de builds embebidos mínimos.
  * En `Release` se aplican `/Gy`, `/OPT:REF`, `/OPT:ICF` (MSVC) y `-ffunction-sections -fdata-sections -Wl,--gc-sections` (GCC/Clang).
* **Higiene hacia Post-v0.1.0 (`docs/roadmap_post_v0.1.0.md`):**
  * Mantener las cabeceras deterministas de `Core` (`Types`, `Allocator`, `Linear/Stack/PoolAllocator`, `MemoryBudget`, `SpscRingBuffer`, `MathTypes`) libres de APIs pesadas del SO para facilitar la futura extracción de `Ixion::EdgeMicro` (RTOS/MCU).
  * Mantener `Ixion::RHI` agnóstico a 2D/3D para que `Ixion::Render2D` / `Ixion::HMI` (v0.2.0) y `Render3D` convivan como clientes hermanos sobre el mismo RHI.

---

## 3. Grafo Actual de Targets CMake y Directorios

Estándar global: **C++20**, warnings estrictos (`/W4 /permissive-` en MSVC; `-Wall -Wextra -Wpedantic` en GCC/Clang).

```text
ixion/
├── CMakeLists.txt           # Raíz: IxionBuildOptions, IXION_BUILD_TESTS, IXION_HEADLESS_ONLY,
│                            #       IXION_ENABLE_VULKAN, IXION_ENABLE_SHADER_COMPILER
├── cmake/                   # toolchain-aarch64-linux-gnu.cmake
├── third_party/
│   ├── glm/                 # Ixion::GLM (SYSTEM INTERFACE, v1.0.3, MIT)
│   ├── entt/                # Ixion::EnTT (SYSTEM INTERFACE, single-header, MIT)
│   ├── vma/                 # Ixion::VMA (SYSTEM INTERFACE, vk_mem_alloc.h, MIT)
│   └── sdl3/                # SDL3::SDL3-static (v3.5.0, zlib, subsistemas recortados, omitido si HEADLESS_ONLY)
├── Core/                    # Ixion::Core (PUBLIC: Ixion::GLM)
│   └── include/ixion/core/  # Types, Log, Assert, Allocator, MemoryBudget, Linear/Stack/PoolAllocator,
│                            # MathTypes, MathUtils, Transform, AABB, Capabilities (con GpuCapabilities::isUma), SpscRingBuffer
├── Platform/                # Ixion::Platform (PUBLIC: Ixion::Core; PRIVATE: SDL3 si !HEADLESS_ONLY)
│   └── include/ixion/platform/ # PlatformTypes (WSI-HAL + NativeWindowHandle), Input, Window (CreatePlatformWindow)
├── RHI/                     # Ixion::RHI (PUBLIC: Ixion::Core, Ixion::Platform; PRIVATE: Vulkan::Vulkan, Ixion::VMA si Vulkan ON)
│   ├── include/ixion/rhi/   # RhiTypes (handles generacionales 8 B, Load/StoreOp), IRhiDevice, IRhiSwapchain, IRhiCommandList
│   └── src/                 # HandlePool, RhiFactory, Null/NullRhiDevice, Vulkan/{VulkanMemory,VulkanHelpers,VulkanDevice,VulkanSwapchain,VulkanCommandList}
├── Engine/                  # Ixion::Engine (PUBLIC: Ixion::Core, Ixion::EnTT)
│   └── include/ixion/engine/   # Scene (TagComponent, TransformComponent, RelationshipComponent)
├── ModuleHost/              # Ixion::ModuleHost (PUBLIC: Ixion::Engine, Ixion::Platform, Ixion::RHI)
│   └── include/ixion/modulehost/ # EngineContext (incluye IRhiDevice*), IUserModule (API v1), ModuleHost
├── Runtime/                 # IxionRuntime (PRIVATE: Ixion::ModuleHost, Ixion::SampleModule)
├── Tools/
│   └── ShaderCompiler/      # Ixion::ShaderCompiler + IxionShaderTool (opcional, PRIVATE: Vulkan::shaderc_combined)
├── Testing/                 # 10 suites CTest en Win / 8 en ARM64 Headless + Samples/IxionSampleModule
│                            # + Shaders/rhi_test.{vert,frag} + Manual/{Platform,RhiVulkan,RhiTriangle}Sandbox
│                            # + validate-windows.bat, validate-arm64.bat, build-and-validate.bat
├── docker/arm64/            # Dockerfile (debian:bookworm-slim + GCC 12.2 aarch64 + CMake + Ninja + file)
├── docs/                    # dev-log.md, Dev_Context.md, roadmap_post_v0.1.0.md, captures/, decisions/ADR-001..013.txt
└── experiments/             # Código desechable de Fase 0 (01-triangle, 02-textured-cube, 03-cross-compile-hello)