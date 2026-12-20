# Ixion Engine — Dev-Log

## Fase 0: Configuración Base y Fundamentos

### 1.1 Entorno, Toolchain y Arquitectura Institucional

#### 1.1.1 Validación de código C++ y Toolchain Dual en PC
* **Procedimiento:** Se configuró el entorno nativo en Windows con Visual Studio 2022 Community (MSVC `19.44.35227.0`, Windows SDK `10.0.26100.0`) y herramientas de compilación LLVM/Clang desde `x64 Native Tools Command Prompt`.
* **Validación:** Compilación y ejecución de `hello.cpp` con MSVC (`cl hello.cpp /EHsc`) y Clang (`clang++ hello.cpp -o hello_clang.exe`). Ambos binarios ejecutaron correctamente imprimiendo `Ixion Engine - Toolchain OK`.

#### 1.1.2 Instalación de Vulkan SDK y sondeo de capacidades
* **Procedimiento:** Se instaló LunarG Vulkan SDK `1.4.350.0` seleccionando cabeceras de GLM, Vulkan Memory Allocator (VMA) y símbolos de depuración del toolchain de shaders. Se excluyeron binarios ARM64 y SDL para respetar la higiene de dependencias (ADR-010).
* **Prueba visual:** Ejecución exitosa de `vkcube` desde consola, validando driver y WSI en Windows.
* **Perfil de hardware (Workstation Tier 2):** Sondeo con `vulkaninfoSDK` confirmando soporte en silicio para:
  * `VK_KHR_buffer_device_address` y `VK_KHR_draw_indirect_count` (camino de geometría primario).
  * `VK_EXT_mesh_shader` (aceleración oportunista).
  * `VK_KHR_dynamic_rendering` y `VK_KHR_dynamic_rendering_local_read`.

#### 1.1.3 Herramientas de diagnóstico gráfico y profiling
* **RenderDoc:** Instalado y validado inyectándolo sobre `vkcube.exe` (captura Frame #962). Se verificó el *Color Pass* (`vkCmdBeginRenderPass` → `vkCmdDraw(36, 1)` → `vkCmdEndRenderPass`) y la presentación (`vkQueuePresentKHR`).
* **NVIDIA Nsight Graphics:** Instalado y validado con *Frame Debugger* sobre `vkcube.exe` (Frame #2515), inspeccionando sincronización (`vkWaitForFences`, `vkAcquireNextImageKHR`) y estado del pipeline (`vkCmdBindPipeline`, `vkCmdBindDescriptorSets`).
* **Tracy Profiler & spdlog:** Binario de Tracy verificado y fuente de `spdlog` reservada para la capa de *logging* en Fase 1.

#### 1.1.4 Estructura del repositorio, licencia y control de versiones
* **Estructura creada (`C:\Ixion_Engine`):** `Core/`, `RHI/`, `Engine/`, `Editor/`, `Runtime/`, `Tools/`, `ModuleHost/`, `Platform/`, `Testing/`, `experiments/`, `docker/`, `docs/` y `third_party/`.
* **Licencia y gobernanza:** Licencia **Apache 2.0** (`LICENSE`), archivo `NOTICE.txt` e higiene estricta de IP (ADR-003 y ADR-011).
* **Control de versiones:** Repositorio Git inicializado en rama `main` con `.gitignore` excluyendo directorios `build/`, cachés de CMake/MSVC y binarios temporales; sincronizado con el remoto público `https://github.com/Drewner/Ixion-Engine.git`.

#### 1.1.5 Architecture Decision Records (ADRs)
* Se documentaron `ADR-001.txt` a `ADR-013.txt` en `docs/decisions/` bajo el formato estándar (*Contexto, Decisión, Consecuencias, Estado*), sellando las decisiones fundacionales del motor.

---

### 1.2 Vulkan Crudo (Parte 1) — El Triángulo y la Sincronización (`experiments/01-triangle`)

#### 1.2.1 Dependencias integradas
* **Vulkan SDK (`1.4.350.0`):** Vinculado vía `find_package(Vulkan REQUIRED)` (`vulkan-1.lib`), con `apiVersion = VK_API_VERSION_1_3`.
* **GLFW (`v3.4`):** Integrado desde código fuente vía `FetchContent` de CMake (sin docs, tests ni ejemplos) para mantener la higiene de dependencias.

#### 1.2.2 Implementación por bloques
* **2.1 Instancia y Validation Layers:** Creación de ventana GLFW, `VkInstance` y activación de `VK_LAYER_KHRONOS_validation`.
* **2.2 Dispositivo Físico, Lógico y Colas:** Selección de GPU discreta, búsqueda de familias de colas gráficas/presentación y creación de `VkDevice`.
* **2.3 Swapchain e Image Views:** Configuración de `VkSurfaceKHR`, preferencia por `VK_FORMAT_B8G8R8A8_SRGB` con `VK_COLOR_SPACE_SRGB_NONLINEAR_KHR`, modo `MAILBOX` con fallback a `FIFO`, 3 imágenes (*triple buffering*) y creación de `VkImageView`.
* **2.4 Render Pass, Pipeline y Shaders:** Creación de `shaders/shader.vert` y `shaders/shader.frag` compilados a SPIR-V con `glslc`, `VkRenderPass` clásico y `Graphics Pipeline` con *viewport* y *scissor* como estado dinámico.
* **2.5 Framebuffers, Command Buffers y Sincronización:** Grabación de órdenes de dibujo y bucle `drawFrame()` con arquitectura de `MAX_FRAMES_IN_FLIGHT = 2`.

#### 1.2.3 Retos técnicos y resoluciones
1. **Validation Layers deprecadas en `VkDevice` (`VUID-VkDeviceCreateInfo-enabledLayerCount-12384`):**
   * *Causa:* Se intentó habilitar `VK_LAYER_KHRONOS_validation` a nivel de dispositivo lógico; Vulkan moderno solo admite validación a nivel de instancia.
   * *Solución:* Se fijó explícitamente `createInfo.enabledLayerCount = 0`.
2. **Error de sintaxis `C2146`/`C2065` en Input Assembly:**
   * *Causa:* Corrupción de caracteres en la macro `VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO`.
   * *Solución:* Limpieza de la declaración en `createGraphicsPipeline()`.
3. **Sync Hazard en presentación (`VUID-vkQueueSubmit-pSignalSemaphores-00067`):**
   * *Causa:* Reutilización prematura de un semáforo de finalización atado al índice de frame de CPU (`2`) frente a un swapchain de `3` imágenes.
   * *Solución:* Separación explícita entre objetos por frame en vuelo (`imageAvailableSemaphores`, `inFlightFences` con tamaño `MAX_FRAMES_IN_FLIGHT`) y semáforos de finalización indexados por imagen del swapchain (`renderFinishedSemaphores[swapchainImages.size()]`), respetando su limpieza independiente en `cleanup()`.

#### 1.2.4 Endurecimiento de ingeniería y notas de diseño para Fase 1
* **Estándar y flags:** Migración de C++17 a `CMAKE_CXX_STANDARD 20`, activación de warnings estrictos (`/W4 /permissive-` en MSVC; `-Wall -Wextra -Wpedantic` en Clang) y copia automática `POST_BUILD` de shaders hacia el directorio del binario en CMake.
* **Convención de geometría:** Cambio a `VK_FRONT_FACE_COUNTER_CLOCKWISE` + `VK_CULL_MODE_BACK_BIT` para alinear el motor al estándar glTF 2.0, corrigiendo el orden de vértices considerando el eje Y invertido de Vulkan y forzando la actualización de assets en build con `--clean-first`.
* **Deuda conocida (Fase 0):** Los retornos de `vkAcquireNextImageKHR` y `vkQueuePresentKHR` (ej. `VK_ERROR_OUT_OF_DATE_KHR`) no gestionan recreación de swapchain en el experimento; el RHI de Fase 1 lo manejará formalmente.
* **Nota de diseño RHI (Render Passes vs Dynamic Rendering):** En Fase 1 se evaluará `VK_KHR_dynamic_rendering` para Tier 2 (Workstation/IMR), manteniendo `VkRenderPass` explícito en caminos TBDR (Tier 1 Jetson/Quest 2 y Tier 0 V710-GLES) para expresar dependencias de *subpass* sin penalizar ancho de banda de memoria.
* **Nota de diseño RHI (Sincronización):** Evaluar *Timeline Semaphores* (core en Vulkan 1.2) para escalar a renderizado multi-pass en Fase 1.
* **Captura RenderDoc:** *(Pendiente de archivar si aún no se guardó: registrar ruta `docs/captures/2026-XX-XX-triangulo-base.rdc`.)*

---

### 1.3 Vulkan Crudo (Parte 2) — Datos a la GPU y Cubo 3D (`experiments/02-textured-cube`)

#### 1.3.1 Implementación por bloques
* **3.1 Vertex Buffers y Staging Memory:** Transición de vértices hardcodeados en shader a un `Vertex Buffer` en `VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT` (VRAM), transferido mediante un `Staging Buffer` (`HOST_VISIBLE | HOST_COHERENT`).
* **3.2 & 3.3 Index Buffers, Uniform Buffers y Descriptores:** Geometría indexada con `VkBuffer` de índices, envío dinámico de matrices Model-View-Projection (GLM, con `ubo.proj[1][1] *= -1` para convención Y de Vulkan) y vinculación vía `DescriptorSetLayout`, `DescriptorPool` y `DescriptorSets`.
* **3.4 Texturas y Pipeline Barriers:** Carga de imágenes con `stb_image.h`, creación de `VkImage` y `VkImageView`, transiciones explícitas de layout (`UNDEFINED` → `TRANSFER_DST_OPTIMAL` → `SHADER_READ_ONLY_OPTIMAL`) mediante barreras de memoria y muestreo con `VkSampler` + coordenadas UV.
* **3.5 Profundidad (Z-Buffer) y Cubo 3D:** Activación de buffer de profundidad (`VK_FORMAT_D32_SFLOAT`), actualización de `VkRenderPass`, `VkFramebuffer` y `VkPipelineDepthStencilStateCreateInfo`, y geometría completa de cubo 3D (24 vértices, 36 índices) rotando con oclusión correcta y cero errores de validación.

#### 1.3.2 Retos técnicos y resoluciones
1. **Conflicto de caché CMake al clonar el experimento:**
   * *Causa:* Al copiar `01-triangle` hacia `02-textured-cube` se arrastró `build/CMakeCache.txt` con rutas antiguas.
   * *Solución:* Eliminación limpia de `build/` y regeneración con `cmake -B build`.
2. **Variable Shadowing bajo `/W4` (`warning C4459`):**
   * *Causa:* El arreglo global `indices` colisionaba en nombre con variables locales `QueueFamilyIndices indices`.
   * *Solución:* Renombrado del arreglo geométrico a `quadIndices` / índices del cubo, recuperando compilación limpia.
3. **Geometría invisible tras aplicar proyección GLM:**
   * *Causa:* Invertir el eje Y (`ubo.proj[1][1] *= -1`) invirtió el *winding order* efectivo a CW, por lo que el *back-face culling* (CCW) descartó las caras frontales.
   * *Solución:* Reordenamiento de los índices para restaurar sentido CCW tras la proyección.
4. **Compilación de shaders, rutas y orientación de textura:**
   * *Causa:* Caracteres ocultos/BOM en `#version 450` al copiar GLSL, desajuste de paréntesis en `CMakeLists.txt`, modulación accidental de `fragColor` sobre la textura y flip vertical UV.
   * *Solución:* Guardado de shaders en UTF-8 sin BOM, corrección de `CMakeLists.txt`, eliminación de la modulación de color en `shader.frag` y corrección de coordenadas UV.
5. **Fragmentación en `main.cpp` al integrar Depth Buffer (`C2535` / `C2011`):**
   * *Causa:* Duplicación de definiciones (`createRenderPass`, `createFramebuffers`, `UniformBufferObject`) durante edición manual sin control de versiones.
   * *Solución:* Resincronización completa de `main.cpp` y adopción de Git para commits atómicos a partir de este hito.
6. **Higiene de IP previa a publicación (ADR-003):**
   * *Acción:* Se eliminó la textura de prueba con marca de terceros y el respaldo `main2222.cpp` antes de publicar el repositorio en GitHub.

---
### 1.4 Despliegue, Emulación y Validación de Canal

#### 1.4.1 Decisión arquitectónica de Cross-Compile (ADR-002 refinado)
* **Procedimiento:** Se evaluaron formalmente las tres alternativas de compilación cruzada (*toolchain hermético en Docker + sysroot externo*, `docker buildx` + QEMU y compilación nativa vía SSH) bajo criterios de reproducibilidad, velocidad de iteración, escalabilidad hacia el editor y mantenimiento.
* **Resultado:** Se refinó `docs/decisions/ADR-002.txt` fijando Docker hermético x86_64→aarch64 para compilación, emulación `--platform linux/arm64` únicamente para ejecución Nivel 1 y SSH nativo reservado a depuración puntual sobre Jetson real.

#### 1.4.2 Dockerfile hermético de cross-compile aarch64
* **Archivo:** `docker/arm64/Dockerfile` basado en `debian:bookworm-slim` sin sysroot incrustado (el sysroot de Jetson se montará como volumen en Fase 2).
* **Ajuste técnico:** Se reemplazó `pkg-config-aarch64-linux-gnu` (nombre de paquete Ubuntu) por `pkg-config` (estándar Debian Bookworm) y se añadió `file` para validar binarios ELF sin utilidades Unix en Windows.
* **Evidencia:**
  * Imagen: `ixion/arm64-toolchain:0.1` (`ID: f39a035ee217`, `147 MB` contenido / `580 MB` en disco).
  * Compilador: `aarch64-linux-gnu-g++ (Debian 12.2.0-14) 12.2.0`.

#### 1.4.3 Hello-World aarch64 y validación por emulación (Nivel 1)
* **Archivos:** `experiments/03-cross-compile-hello/main.cpp`, `CMakeLists.txt` (C++20, `-Wall -Wextra -Wpedantic`) y `cmake/toolchain-aarch64-linux-gnu.cmake`.
* **Validación de arquitectura (`file`):** `ELF 64-bit LSB pie executable, ARM aarch64, version 1 (SYSV), dynamically linked, interpreter /lib/ld-linux-aarch64.so.1`.
* **Ejecución emulada (`--platform linux/arm64`):** Imprimió `Hello, aarch64 from Ixion`, `sizeof(void*): 8 bytes`, `sizeof(size_t): 8 bytes`, `Endianness: Little-Endian` y `Target Arch Macro: __aarch64__`.

#### 1.4.4 Validación de canal Quest 2 vía ADB (ADR-008)
* **Herramientas:** Android SDK Platform-Tools (`adb` standalone, sin Android Studio).
* **Dispositivo y SO:** Meta Quest 2 reconocido por `adb devices` — Versión de Android (`ro.build.version.release`): `[ANOTAR VERSIÓN]`.
* **Validación:** *Roundtrip* exitoso (`adb push test.txt /sdcard/Download/` → `adb pull` → verificación binaria idéntica con `fc`). Canal listo para validación Adreno/XR en Fase 2.

#### 1.4.5 Harness Nivel 1 ("one-click") y cierre de Fase 0
* **Script:** `Testing/build-and-validate.bat` automatiza verificación/construcción de imagen Docker, cross-compile con Ninja/CMake, validación ELF `aarch64`, ejecución emulada y reporte `PASS`/`FAIL`.
* **Validación:** Ejecución sin argumentos desde `x64 Native Tools Command Prompt` en `PASS` y verificación de no-regresión positiva sobre `experiments/02-textured-cube` (`TexturedCube.exe`) en x86_64 nativo.
* **Hito desbloqueado:** Material base listo para *Writeup #1* ("Setting up a hermetic Docker cross-compile pipeline for Vulkan on embedded ARM").

---

## Fase 1: Core Engine Foundation

### 2.1 Estrategia de Dependencias, Build Base, Logging y Memoria (Semana 5)

#### 2.1.1 Política de dependencias ultra-livianas y herméticas
* **Decisión:** Se adoptó una estrategia de **vendoring selectivo en `third_party/`** + **cero dependencias externas en `Core/Log`** + **compilación condicional y *dead-code stripping*** en el linker (`/Gy`, `/OPT:REF`, `/OPT:ICF` en MSVC; `-ffunction-sections -fdata-sections -Wl,--gc-sections` en GCC/Clang).
* **Justificación:** Mantiene el ejecutable final mínimo para hardware embebido básico, evita sobrecarga de plantillas de `spdlog`/`fmt` en Tier 0, elimina la necesidad de red o `git` dentro del contenedor hermético `ixion/arm64-toolchain:0.1` (ADR-002) y facilita la trazabilidad de licencias bajo Apache 2.0 (ADR-011).

#### 2.1.2 Super-estructura CMake y núcleo base (`Core`)
* **Archivos creados:** `CMakeLists.txt` raíz (C++20, `/W4 /permissive-`, `-Wall -Wextra -Wpedantic`, opciones `IXION_BUILD_TESTS` e `IXION_HEADLESS_ONLY`), `Core/CMakeLists.txt`, `Core/include/ixion/core/Types.h`, `Assert.h`, `Log.h` y `Core/src/Log.cpp`.
* **Logger cero-dependencias:** Implementado con buffer en *stack* (sin asignaciones en *heap*), marcas de tiempo monotónicas (`steady_clock`), seguridad multihilo y descarte en tiempo de compilación vía `IX_MIN_LOG_LEVEL` (0 bytes en Release para logs `DEBUG`).

#### 2.1.3 Allocators y presupuesto estricto "as-if-Tier-0"
* **Archivos creados:** `Allocator.h`, `MemoryBudget.{h,cpp}`, `LinearAllocator.{h,cpp}`, `StackAllocator.{h,cpp}` y `PoolAllocator.{h,cpp}`.
* **Diseño:**
  * `MemoryBudget`: control atómico *lock-free* (CAS) con techo configurable y modo estricto `ConfigureAsIfTier0()` que rechaza asignaciones de forma determinista al superar el límite.
  * `LinearAllocator`: arena O(1) con alineación explícita y liberación en bloque (`Reset`).
  * `StackAllocator`: asignación LIFO con marcadores (`GetMarker` / `FreeToMarker`) y cero sobrecarga de cabeceras por bloque.
  * `PoolAllocator`: bloques de tamaño fijo con lista libre intrusiva (*intrusive free-list*) y validación de límites/alineación en `Deallocate`.
  * Memoria de respaldo portable mediante `::operator new(size, std::align_val_t, std::nothrow)` sin `#ifdef` de plataforma.

#### 2.1.4 Validación unitaria (`Testing/Unit/MemoryTests.cpp`)
* **Cobertura:** Pruebas automatizadas vía CTest (`IxionMemoryTests`) verificando alineaciones de 8/16/64 bytes, agotamiento y reinicio de `LinearAllocator`, reversión por marcadores en `StackAllocator`, ciclo completo y rechazo de tamaños/alineaciones inválidas en `PoolAllocator`, y cumplimiento exacto del techo *as-if-Tier-0* en `MemoryBudget`.
* **Resultado:** Compilación limpia (0 warnings) y `1/1` suite en `PASS` en Windows x86_64 (`Debug` y `Release`).

### 2.2 Capa Matemática con GLM y Portabilidad 

#### 2.2.1 Vendoring offline de GLM y gobernanza Apache 2.0
* **Procedimiento:** Se vendorearon las cabeceras de GLM (versión `1.0.3 (GLM_VERSION_MAJOR 1, MINOR 0, PATCH 3).`, licencia MIT) en `third_party/glm/glm` junto a `third_party/glm/CMakeLists.txt` (`Ixion::GLM`), manteniendo el árbol compilable 100% sin red tanto en Windows como en el futuro Gate ARM64 de Docker.
* **Higiene de compilación y licencia:** El directorio de GLM se expone como `SYSTEM INTERFACE` con `GLM_FORCE_RADIANS`, `GLM_FORCE_DEPTH_ZERO_TO_ONE` y `GLM_FORCE_SILENT_WARNINGS`; atribución registrada en `NOTICE.txt` (ADR-011).

#### 2.2.2 Convenciones matemáticas, ABI y política SIMD diferida (`Core/Math`)
* **Archivos creados:** `Core/include/ixion/core/MathTypes.h`, `MathUtils.h`, `Transform.h`, `AABB.h` y `Core/src/Math.cpp`.
* **Convenciones fijadas:** Sistema de mano derecha alineado a glTF 2.0 (`+X` derecha, `+Y` arriba, `-Z` frente), profundidad Vulkan `[0, 1]` y flip de eje Y encapsulado en `math::PerspectiveVulkan` / `math::OrthographicVulkan`.
* **Portabilidad:** Se añadieron `static_assert` de `sizeof`/`alignof` sobre `Vec2/3/4`, `Quat`, `Mat4`, `Transform` (40 bytes) y `AABB` (24 bytes) para detectar divergencias de ABI entre `x86_64` y `aarch64`. Las optimizaciones SIMD (SSE/NEON) quedan diferidas a *hotpaths* perfilados con Tracy.

#### 2.2.3 Validación unitaria (`Testing/Unit/MathTests.cpp`)
* **Cobertura:** Composición `T * R * S` y ortonormalidad en `Transform`, conversión cuaternión↔Euler, mapeo `[0, 1]` de planos near/far y flip Y en `PerspectiveVulkan`, `LookAt` de mano derecha y expansión/intersección/transformación de `AABB`.
* **Resultado:** Compilación con 0 warnings y `2/2` suites en `PASS` (`IxionMemoryTests` + `IxionMathTests`) en `Debug` y `Release`.

### 2.3 Platform Layer, WSI/HAL y SDL3 

#### 2.3.1 Vendoring recortado de SDL3 y modo Headless
* **Dependencia:** Se vendoreó SDL3 (versión `[VERSIÓN_SDL3]`, licencia zlib) en `third_party/sdl3/` y se registró su atribución en `NOTICE.txt` (ADR-011).
* **Recorte de binario:** En `Platform/CMakeLists.txt` se enlaza estáticamente `SDL3::SDL3-static` desactivando todos los subsistemas innecesarios (audio, cámara, joystick, haptic, hidapi, sensor, power, tray, dialog, gpu, render 2D y tests). Bajo `IXION_HEADLESS_ONLY=ON`, SDL3 queda completamente excluido del grafo de compilación.

#### 2.3.2 Frontera WSI/HAL, Input y Ventana (`Platform/`)
* **Archivos creados:** `PlatformTypes.h`, `Input.h`, `Window.h`, `PlatformDetection.cpp`, `Input.cpp`, `NullWindow.{h,cpp}`, `SdlWindow.{h,cpp}` y `WindowFactory.cpp`.
* **Aislamiento de plataforma:** Las cabeceras públicas no exponen `windows.h` ni cabeceras de SDL3. `NativeWindowHandle` extrae `HWND`/`HINSTANCE` en Win32 vía `SDL_GetWindowProperties` (y deja preparados los hooks de Wayland/X11 para Linux en Fase 2), desacoplando al futuro RHI Vulkan del sistema de ventanas.
* **Input sin asignaciones:** `InputState` gestiona estados `Down`/`Pressed`/`Released` y deltas de ratón en arreglos fijos de stack sin *heap*.

#### 2.3.3 Validación unitaria e interactiva
* **CTest (`IxionPlatformTests`):** Validación de detección OS/WSI, transiciones de `InputState` y ciclo de vida de `NullWindow` en modo *headless*. Resultado: `3/3` suites en `PASS` (`Debug` y `Release`, 0 warnings).
* **Sandbox (`IxionPlatformSandbox`):** Verificado arranque `--headless` (5 frames sin GUI) y ventana SDL3 en Windows (`WSI=Win32`, `nativeHandle=VALID`, eventos de teclado, ratón, resize y cierre limpio con `ESC`).

### 2.4 Capability Detection, ECS (EnTT) y Concurrencia Lock-Free (Semana 8 — Parte A)

#### 2.4.1 Capa de Detección de Capacidades y Tier Policy (ADR-004)
* **Archivos creados:** `Core/include/ixion/core/Capabilities.h` y `Core/src/Capabilities.cpp`.
* **Funcionalidad:** Sondeo portable de arquitectura CPU (`x86_64` / `aarch64`), núcleos lógicos y RAM física/disponible (`GlobalMemoryStatusEx` aislado en `.cpp` para Win32; `sysconf` para Linux), estructura `GpuCapabilities` reservada para el RHI del Mes 3, resolución automática a `Tier0`/`Tier1`/`Tier2`, soporte de *override* por CLI (`--tier=0|1|2`) y archivo (`ixion.cfg`), y enlace directo con `MemoryBudget` (forzar `Tier0` activa automáticamente `ConfigureAsIfTier0()`).

#### 2.4.2 Ring Buffer SPSC Lock-Free (`Core/Concurrency`)
* **Archivo creado:** `Core/include/ixion/core/SpscRingBuffer.h`.
* **Diseño:** Cola circular *single-producer / single-consumer* de capacidad potencia de dos para elementos *trivially copyable*, con índices monotónicos atómicos (`memory_order_acquire` / `memory_order_release`) separados en líneas de caché de 64 bytes (`alignas(64)`) para evitar *false sharing*, preparada para telemetría SocketCAN/UDP y audio.

#### 2.4.3 ECS con EnTT y Jerarquía de Escena (`Engine/`)
* **Dependencia:** Se vendoreó **EnTT** single-header (versión `[VERSIÓN_ENTT]`, licencia MIT) en `third_party/entt/include/entt/entt.hpp` como target `SYSTEM INTERFACE` (`Ixion::EnTT`), con atribución en `NOTICE.txt` (ADR-011).
* **Archivos creados:** `Engine/CMakeLists.txt`, `Engine/include/ixion/engine/Scene.h` y `Engine/src/Scene.cpp`.
* **Diseño:** `Scene` envuelve `entt::registry` con `TagComponent` (buffer fijo de 64 bytes sin *heap*), `TransformComponent` (local + matriz mundo + *dirty flag*) y `RelationshipComponent` (lista intrusiva `parent`/`firstChild`/`prevSibling`/`nextSibling`), incluyendo protección contra ciclos en `SetParent`, destrucción completa de subárboles y propagación jerárquica de transformaciones.

#### 2.4.4 Validación unitaria (`6/6` suites en CTest)
* **Suites añadidas:** `IxionCapabilitiesTests`, `IxionConcurrencyTests` (estrés multihilo con 250,000 tramas CAN simuladas sin pérdidas ni desorden) e `IxionSceneTests` (jerarquías, reparentado, prevención de ciclos y destrucción de subárboles).
* **Resultado:** Compilación limpia (`0 warnings`) y `6/6` suites en `PASS` en `Debug` y `Release`.
#### 2.4.5 Evaluación de alcance embebido MCU y Roadmap Post-v0.1.0
* **Documento creado:** `docs/roadmap_post_v0.1.0.md`.
* **Decisión:** El alcance de v0.1.0 se mantiene intacto. Se documentó la evolución modular post-v0.1.0 hacia perfiles componibles (`Ixion::Render2D` / `Ixion::HMI` desacoplados del 3D en v0.2.0) y el target `Ixion::EdgeMicro` (*Companion SDK* para FreeRTOS/Zephyr en STM32, ESP32 y NXP i.MX RT sin stack 3D, complementable con LVGL en v0.3.0), fijando desde hoy la higiene de cabeceras en `Core` y `RHI`.
### 2.5 ModuleHost v0, Frontera ADR-013 y Runtime

#### 2.5.1 Contrato de módulo y frontera de estado persistente (`ModuleHost/`)
* **Archivos creados:** `ModuleHost/CMakeLists.txt`, `EngineContext.h`, `IUserModule.h`, `ModuleHost.h` y `ModuleHost.cpp`.
* **Diseño (ADR-013):** `EngineContext` expone punteros no propietarios hacia la escena ECS (`Scene`), capacidades/política de tier, `MemoryBudget`, arena por frame (`IAllocator`), `InputState` y `TelemetryQueue` (`SpscRingBuffer<TelemetrySample, 256>`). `IUserModule` fija el ciclo `OnInit` / `OnFixedUpdate` / `OnUpdate` / `OnShutdown` con verificación de `kModuleApiVersion` y fábrica `create`/`destroy` (`ModuleDescriptor`) lista para evolucionar a carga dinámica DLL/`.so` en v0.2+/v0.3+.

#### 2.5.2 Módulo de validación y ejecutable limpio (`Testing/Samples` y `Runtime/`)
* **Archivos creados:** `Testing/Samples/SampleModule.{h,cpp}`, `Testing/Samples/CMakeLists.txt`, `Runtime/src/main.cpp` y `Runtime/CMakeLists.txt`.
* **Ejecutable `IxionRuntime`:** Orquesta la inicialización ordenada `Capabilities → MemoryBudget → Platform → Engine → ModuleHost`, soporta `--tier=0|1|2`, `--config=<archivo>`, `--headless` y `--max-frames=<N>`, ejecuta `fixed_update` desacoplado a 60 Hz y realiza el apagado en orden inverso.
* **Comportamiento sin estado en `IxionSampleModule`:** Almacena la jerarquía (`CAT797F_Chassis` → `CAT797F_Cabin`) y el progreso de simulación íntegramente en `EngineContext::scene`, usa la arena por frame y publica telemetría en `TelemetryQueue` sin destruir el estado persistente del motor en `OnShutdown`.

#### 2.5.3 Validación unitaria y de integración en Windows (`7/7` suites)
* **CTest (`IxionModuleHostTests`):** Verifica rechazo de incompatibilidad de versión de API, ciclo de vida completo y **prueba práctica de la frontera ADR-013** (descargar la instancia del módulo y volver a inicializar una nueva sobre el mismo `EngineContext` conserva las 2 entidades y continúa la posición y secuencia de telemetría sin duplicados).
* **Resultado:** `7/7` suites en `PASS` (`Debug` y `Release`, 0 warnings) y validación positiva de `IxionRuntime.exe` en `--headless` con `--tier=0/1/2` y en ventana SDL3 nativa.

### 2.6 Gate Nivel 1 (Docker ARM64), Gobernanza y Cierre 

#### 2.6.1 Infraestructura de validación dual (`cmake/` y `Testing/`)
* **Archivos creados/actualizados:** `cmake/toolchain-aarch64-linux-gnu.cmake` (toolchain oficial fuera de `experiments/`), `Testing/validate-windows.bat`, `Testing/validate-arm64.bat` y `Testing/build-and-validate.bat`.
* **Separación ADR-010:** `validate-windows.bat` valida el ciclo diario sin requerir Docker; `validate-arm64.bat` encapsula el Gate Nivel 1 en Docker (`ixion/arm64-toolchain:0.1`, `-DIXION_HEADLESS_ONLY=ON -DCMAKE_BUILD_TYPE=Release`).

#### 2.6.2 Resultados del Gate Nivel 1 (`build-and-validate.bat`)
* **Windows x86_64 (`MSVC 19.44`, Release):** Compilación con `0 warnings` (SDL3 v3.5.0 estático con subsistemas recortados) y `7/7` suites en `PASS` (`0.08 s`).
* **Linux ARM64 (`GCC 12.2.0`, Release, Headless):** Cross-compile completo (`37/37` targets con Ninja) con `0 warnings` bajo `-Wall -Wextra -Wpedantic`.
* **Binario generado:** `build-arm64/Runtime/IxionRuntime` confirmado como `ELF 64-bit LSB pie executable, ARM aarch64` con un tamaño de **`185 KB`** (*not stripped*).
* **Emulación `--platform linux/arm64`:**
  * Las `7/7` suites unitarias (`Memory`, `Math`, `Platform`, `Capabilities`, `Concurrency`, `Scene`, `ModuleHost`) pasaron sin errores.
  * `IxionRuntime --headless --max-frames=5` validado en `--tier=0` (`GLES 3.1`, `64 MB`, `strict=ON`), `--tier=1` (`Vulkan 1.2/1.3`, `512 MB`, `strict=ON`) y `--tier=2` (`Vulkan 1.2/1.3`, `2048 MB`, `strict=OFF`), reportando en los tres casos `arch=aarch64`, `OS=Linux`, carga correcta de `IxionSampleModule`, `entities=2`, `telemetrySamples=5` y `memPeak=262144 bytes`.

#### 2.6.3 Gobernanza documental y cierre de hito
* **Gobernanza Apache 2.0 (ADR-011):** `NOTICE.txt` actualizado con GLM (MIT), SDL3 (zlib) y EnTT (MIT); cero dependencias GPLv2-only.
* **Contexto vivo de desarrollo:** Se creó `docs/Dev_Context.md` consolidando axiomas, grafo de targets CMake, convenciones y estado actual para mantenimiento y onboarding.
* **Hito sellado:** completado y etiquetado como `v0.0.1-core-foundation`.

---

## Fase 1: RHI Vulkan Parte 1

### 3.1 Interfaz RHI Agnóstica y Backend `NullRHI` (Parte A)

#### 3.1.1 Contratos públicos desacoplados (`RHI/include/ixion/rhi/`)
* **Archivos creados:** `RhiTypes.h`, `IRhiSwapchain.h`, `IRhiCommandList.h`, `IRhiDevice.h` y `RHI/CMakeLists.txt`.
* **Diseño:** API 100% agnóstica a Vulkan/GLES y a 2D/3D (cero inclusión de `vulkan.h`, `windows.h` o `SDL.h` en cabeceras públicas). Recursos gestionados por handles tipados generacionales de 8 bytes (`RhiBufferHandle`, `RhiTextureHandle`, `RhiShaderHandle`, `RhiPipelineHandle`), operaciones explícitas `RhiLoadOp`/`RhiStoreOp` para optimizar arquitecturas TBDR (Jetson/Quest 2/V710) y convención `CounterClockwise` + `Back` culling alineada a glTF 2.0.
* **Opciones CMake preparadas:** Se agregaron `IXION_ENABLE_VULKAN` e `IXION_ENABLE_SHADER_COMPILER` en el `CMakeLists.txt` raíz para mantener compilaciones mínimas en perfiles embebidos y *headless*.

#### 3.1.2 Pool generacional reutilizable y `NullRHI` (`RHI/src/`)
* **Archivos creados:** `RHI/src/HandlePool.h`, `RHI/src/RhiFactory.cpp` y `RHI/src/Null/NullRhiDevice.{h,cpp}`.
* **Funcionalidad:** Backend sin dependencias gráficas que valida descriptores, rastrea conteo de recursos vivos y bytes GPU estimados (detección de fugas en destructor), protege contra handles obsoletos al reciclar slots y soporta el ciclo completo de `Swapchain` + `CommandList` para pruebas y Gate Nivel 1.

#### 3.1.3 Validación unitaria (`Testing/Unit/RhiNullTests.cpp`)
* **Resultado:** `8/8` suites en `PASS` (`Debug` y `Release`, `0 warnings` bajo `/W4 /permissive-`), verificando protección contra handles obsoletos, rechazo de SPIR-V/descriptores inválidos, manejo de estado `Minimized`/resize y cero fugas de recursos.

### 3.2 Backend Vulkan Base: Instancia, Sondeo GPU y Swapchain (Parte B)

#### 3.2.1 `VulkanDevice` y sondeo real hacia `Core/Capabilities` (ADR-004)
* **Archivos creados/actualizados:** `RHI/src/Vulkan/VulkanDevice.{h,cpp}`, `RHI/src/RhiFactory.cpp`, `RHI/CMakeLists.txt` y `Core/include/ixion/core/Capabilities.h` (`GpuCapabilities::isUma`).
* **Implementación:** Inicialización de `VkInstance` (`VK_API_VERSION_1_3`) con `VK_LAYER_KHRONOS_validation` y `VK_EXT_debug_utils` enrutado a `IX_LOG_WARN`/`IX_LOG_ERROR`. Selección de GPU física con soporte gráfico + presentación Win32 (`vkGetPhysicalDeviceWin32PresentationSupportKHR`), creación de `VkDevice` con `enabledLayerCount = 0` (cumpliendo la spec moderna) y sondeo en runtime de `VRAM`, `isTbdr`, `isUma`, `bufferDeviceAddress`, `drawIndirectCount` y `VK_EXT_mesh_shader`.
* **Contención de dependencias:** `Vulkan::Vulkan` y `VK_USE_PLATFORM_WIN32_KHR` quedan encapsulados como `PRIVATE` dentro de `IxionRHI` y se omiten por completo cuando `IXION_HEADLESS_ONLY=ON`.

#### 3.2.2 Puente `NativeWindowHandle` → `VkSurfaceKHR` y `VulkanSwapchain`
* **Archivos creados:** `RHI/src/Vulkan/VulkanSwapchain.{h,cpp}`.
* **Cierre de deuda Fase 0:** Creación de `VkSurfaceKHR` directamente desde `NativeWindowHandle` (sin incluir SDL3 en `RHI`), formato preferido `VK_FORMAT_B8G8R8A8_SRGB`, `MAILBOX` con fallback a `FIFO`, *triple buffering*, sincronización con `MAX_FRAMES_IN_FLIGHT = 2` y semáforos `renderFinished` indexados por imagen del swapchain. Soporta recreación limpia ante `VK_ERROR_OUT_OF_DATE_KHR` / `VK_SUBOPTIMAL_KHR`, redimensionado en vivo y pausa controlada al minimizar (`extent == 0x0`).

#### 3.2.3 Validación en Windows (`Testing/Manual/RhiVulkanSandbox.cpp`)
* **Hardware reportado:** `[ANOTAR NOMBRE GPU, VRAM Y PERFIL REPORTADO EN LOG]`.
* **Resultado:** `8/8` suites CTest en `PASS` (`Debug` y `Release`, `0 warnings`) y prueba interactiva de `IxionRhiVulkanSandbox` aprobada (clear de swapchain, redimensionado repetido, minimizado/restauración y cierre limpio con `0` errores de Validation Layers).
### 3.3 Recursos GPU (`Buffer`, `Texture`, `Pipeline`) y VMA

#### 3.3.1 Vendoring offline de VMA (`third_party/vma/`)
* **Dependencia:** Se vendoreó `vk_mem_alloc.h` (licencia MIT) desde el LunarG Vulkan SDK en `third_party/vma/include/vk_mem_alloc.h` como target `SYSTEM INTERFACE` (`Ixion::VMA`), compilado en una sola unidad (`RHI/src/Vulkan/VulkanMemory.cpp`) y enlazado como `PRIVATE` dentro de `IxionRHI` solo cuando Vulkan está activo. Atribución añadida en `NOTICE.txt` (ADR-011).

#### 3.3.2 Gestión de memoria UMA vs. Discreta, Recursos y Caché de RenderPass (`RHI/src/Vulkan/`)
* **Archivos creados/actualizados:** `VulkanHelpers.h`, `VulkanMemory.cpp`, `VulkanDevice.{h,cpp}`, `RHI/src/HandlePool.h` (`ForEachLive`/`Clear`) y `RHI/CMakeLists.txt`.
* **Buffers (`VulkanBuffer`):** Diferenciación automática por perfil de hardware:
  * `GpuOnly` en GPU discreta (ej. RTX 3060 Ti): asigna en `DEVICE_LOCAL` y ejecuta subidas vía *staging buffer* transitorio + fence sobre `m_transferCommandPool`.
  * `GpuOnly` en UMA (ej. Jetson Orin / X1200 / Adreno): intenta memoria `DEVICE_LOCAL | HOST_VISIBLE` mapeada para escritura directa sin copias redundantes, con fallback seguro a *staging*.
  * `CpuToGpu` / `GpuToCpu`: memoria mapeada con `vmaFlushAllocation`.
* **Texturas, Shaders y Pipelines:** `VulkanTexture` (`vmaCreateImage` + `VkImageView` color/depth + helper `TransitionTextureLayout`), `VulkanShaderModule` (validación SPIR-V), caché `GetOrCreateRenderPass` parametrizado por formato y `LoadOp`/`StoreOp` (consciente de TBDR), y `VulkanGraphicsPipeline` con estado dinámico de *viewport*/*scissor*, layout de vértices y convención CCW + *back-face culling*.

#### 3.3.3 Validación automatizada (`Testing/Unit/RhiVulkanTests.cpp`)
* **Cobertura:** Prueba real sobre RTX 3060 Ti con *Validation Layers* activas: creación/subida de `VertexBuffer` (`GpuOnly` vía staging) y `UniformBuffer` (`CpuToGpu`), creación de texturas `RGBA8_SRGB` y `D32_FLOAT`, compilación/carga de `rhi_test.{vert,frag}.spv`, creación de `VkGraphicsPipeline` con profundidad y verificación de cero fugas (`HasLeaks() == false`, `allocatedGpuBytes == 0`) al destruir `VmaAllocator`.
* **Resultado:** `9/9` suites CTest en `PASS` (`Debug` y `Release`, `0 warnings`).

### 3.4 Pipeline de Compilación de Shaders GLSL → SPIR-V

#### 3.4.1 Módulo opcional `Tools/ShaderCompiler` (`Ixion::ShaderCompiler` y `IxionShaderTool`)
* **Archivos creados:** `Tools/ShaderCompiler/CMakeLists.txt`, `Tools/ShaderCompiler/include/ixion/tools/ShaderCompiler.h`, `Tools/ShaderCompiler/src/ShaderCompiler.cpp` y `Tools/ShaderCompiler/src/ShaderToolMain.cpp`.
* **Contención de dependencias:** Enlazado de forma estrictamente `PRIVATE` contra `Vulkan::shaderc_combined` (LunarG Vulkan SDK `1.4.350.0`, licencia Apache 2.0, registrado en `NOTICE.txt`) y condicionado por `IXION_ENABLE_SHADER_COMPILER AND NOT IXION_HEADLESS_ONLY`. `Ixion::Core`, `Ixion::RHI` e `IxionRuntime` embebido no arrastran *glslang* ni *SPIRV-Tools*.
* **Funcionalidad:** Compilación GLSL → SPIR-V (Vulkan 1.3 / SPIR-V 1.6) en memoria o desde archivo para etapas `Vertex`, `Fragment` y `Compute`, soporte de permutaciones por macros (`-D`), perfiles optimizado (`Release`) vs. información de depuración (`Debug`), caché por *timestamp* en disco y herramienta CLI `IxionShaderTool`.

#### 3.4.2 Validación unitaria y CLI (`Testing/Unit/ShaderCompilerTests.cpp`)
* **Cobertura:** Compilación de *vertex*/*fragment*/*compute* validando el *magic number* SPIR-V (`0x07230203`), permutaciones de macros `#define`, reporte estructurado de errores de sintaxis con nombre de archivo, inferencia de etapa por extensión y caché en disco por *timestamp*.
* **Resultado:** `10/10` suites CTest en `PASS` (`Debug` y `Release`, `0 warnings`) y validación CLI de `IxionShaderTool.exe` con acierto de caché verificado.
### 3.5 `VulkanCommandList`, Integración en Runtime y Primer Triángulo vía RHI (Parte A)

#### 3.5.1 `VulkanCommandList` y `VkFramebuffer` por Swapchain (`RHI/src/Vulkan/`)
* **Archivos creados/actualizados:** `VulkanCommandList.{h,cpp}`, `VulkanSwapchain.{h,cpp}`, `VulkanDevice.{h,cpp}` y `RHI/CMakeLists.txt`.
* **Implementación:** Grabación agnóstica completa (`Begin`, `End`, `BeginRenderPass`, `EndRenderPass`, `SetViewport`, `SetScissor`, `BindPipeline`, `BindVertexBuffer`, `BindIndexBuffer`, `Draw`, `DrawIndexed`) con doble *command buffer* (`kMaxFramesInFlight = 2`) sincronizado con `imageAvailableSemaphores`, `inFlightFences` y `renderFinishedSemaphores` por imagen del swapchain. `VulkanSwapchain` crea y recrea automáticamente sus `VkFramebuffer` en cada *resize*.

#### 3.5.2 Integración en `ModuleHost` y `IxionRuntime` (ADR-013)
* **Archivos actualizados:** `ModuleHost/CMakeLists.txt`, `EngineContext.h`, `Runtime/src/main.cpp` y `Testing/Unit/ModuleHostTests.cpp`.
* **Resultado:** `EngineContext` expone `IRhiDevice*` manteniendo el aislamiento total de Vulkan. `IxionRuntime` opera con `VulkanDevice` + `IRhiSwapchain` (con presentación `FIFO` que elimina el *busy-wait* del bucle) en escritorio y con `NullRhiDevice` en modo `--headless`. Apagado estricto en orden inverso (`WaitIdle` → `ModuleHost` → `Swapchain` → `RhiDevice` → `Window`).

#### 3.5.3 Primer Triángulo 100% por `Ixion::RHI` y Captura RenderDoc
* **Archivo creado:** `Testing/Manual/RhiTriangleSandbox.cpp` (cero llamadas `vk*` fuera de `RHI/src/Vulkan/`).
* **Flujo probado:** Compilación GLSL → SPIR-V vía `Ixion::ShaderCompiler`, subida de *Vertex Buffer* CCW por VMA (*staging*), `VulkanGraphicsPipeline` con *back-face culling* y renderizado interactivo con *resize*, minimizado y restauración en vivo.
* **Validación:** `10/10` suites CTest en `PASS` (`Debug` y `Release`, `0 warnings`), `0` errores de Validation Layers, `liveLeaks=NO` (`gpuBytes=0`) al salir y captura archivada en `docs/captures/rhi-triangle-baseline.rdc`.

### 3.6 Gate Nivel 1 (Windows + ARM64), Gobernanza  (Parte B)

#### 3.6.1 Actualización del Harness Nivel 1 (`Testing/validate-arm64.bat`)
* **Cambios:** Se fijaron explícitamente `-DIXION_HEADLESS_ONLY=ON -DIXION_ENABLE_VULKAN=OFF -DIXION_ENABLE_SHADER_COMPILER=OFF` para la compilación cruzada embebida, se añadió `IxionRhiNullTests` al lote emulado (`8` suites) y se agregó verificación de `NullRhiDevice initialized` en las corridas de `IxionRuntime`.

#### 3.6.2 Resultados del Gate Nivel 1 (`Testing/build-and-validate.bat`)
* **Windows x86_64 (`MSVC 19.44`, Release):** Compilación limpia (`0 warnings`) incluyendo `IxionRHI` (Vulkan + VMA) y `IxionShaderCompiler` (`shaderc`), y **`10/10` suites CTest en `PASS`** (`0.95 s`).
* **Linux ARM64 (`GCC 12.2.0`, Release, Headless + NullRHI):** Cross-compile completo (`25/25` pasos incrementales con Ninja) con `0 warnings` bajo `-Wall -Wextra -Wpedantic`, confirmando cero fugas de dependencias de Vulkan o `shaderc` en el perfil embebido.
* **Binario generado:** `build-arm64/Runtime/IxionRuntime` verificado como `ELF 64-bit LSB pie executable, ARM aarch64` con un tamaño de **`192 KB`** (*not stripped*, solo `+7 KB` respecto a la anterior version tras integrar `Ixion::RHI`).
* **Emulación `--platform linux/arm64`:**
  * Las **`8/8` suites unitarias** (`Memory`, `Math`, `Platform`, `Capabilities`, `Concurrency`, `Scene`, `ModuleHost`, `RhiNull`) pasaron sin errores.
  * `IxionRuntime --headless --max-frames=5` validado en `--tier=0`, `--tier=1` y `--tier=2`, reportando `NullRhiDevice initialized`, `arch=aarch64`, `OS=Linux`, `IxionSampleModule` cargado, `entities=2`, `telemetrySamples=5` y `memPeak=262144 bytes`.

#### 3.6.3 Gobernanza documental y cierre de hito
* **Apache 2.0 (ADR-011):** `NOTICE.txt` consolidado con GLM (MIT), SDL3 (zlib), EnTT (MIT), VMA (MIT) y `shaderc` (Apache 2.0).
* **Referencia viva:** `docs/Dev_Context.md` actualizado con el grafo (`RHI`, `VMA`, `Tools/ShaderCompiler`), contratos RHI y métricas del Gate Nivel 1.

---

## Fase 1: RHI Vulkan Parte 2 y Base 3D 

### 4.1 Bloque M4-1: Extensión Agnóstica del RHI y `NullRhiDevice` ( Parte A)

#### 4.1.1 Flujo híbrido de desarrollo (`GEMINI.md` + Antigravity CLI)
* **Configuración:** Se adoptó un flujo híbrido manteniendo decisiones de arquitectura, specs, auditoría de diffs y control de Git bajo supervisión manual, delegando ediciones multi-archivo y ciclos `cmake`/`ctest` a Antigravity CLI en modo `plan`/`default` (sin modo `auto` ni permisos de red/push). Se creó `GEMINI.md` en la raíz remitiendo a `docs/Dev_Context.md` y a los ADRs 001–013.

#### 4.1.2 Contratos públicos ampliados (`RHI/include/ixion/rhi/`)
* **Archivos modificados:** `RhiTypes.h`, `IRhiDevice.h` e `IRhiCommandList.h` (`IRhiSwapchain.h` reservado sin cambios para M4-2).
* **Nuevas primitivas agnósticas (sin *heap* y sin headers de Vulkan/SO):**
  * Handles generacionales de 8 bytes (`sizeof == 8`, `alignof == 4` protegidos por `static_assert`): `RhiSamplerHandle`, `RhiDescriptorSetLayoutHandle` y `RhiDescriptorSetHandle`.
  * Configuración de `RhiSamplerDesc` (filtros `Nearest`/`Linear`, direccionamiento `Repeat`/`ClampToEdge`, `maxAnisotropy`), `RhiDescriptorType` (`UniformBuffer`, `StorageBuffer`, `CombinedImageSampler`), `RhiShaderStageFlags`, `RhiDescriptorSetLayoutDesc` (arreglo fijo sin *heap*, límite `16` bindings), `RhiDescriptorWrite`, `RhiPushConstantRange` (límite `128` bytes, múltiplos de `4`) y `RhiDepthAttachmentDesc` (solo tipos, con `Clear` + `DontCare` por defecto para TBDR).
  * Métodos añadidos: `UploadTextureData` (mip 0), `Create/DestroySampler`, `Create/DestroyDescriptorSetLayout`, `Create/DestroyDescriptorSet`, `UpdateDescriptorSet` en `IRhiDevice`, y `BindDescriptorSet` / `PushConstants` (retornando `bool`) en `IRhiCommandList`.
  * Contadores de fugas ampliados en `RhiResourceStats` (`liveSamplers`, `liveDescriptorLayouts`, `liveDescriptorSets`).

#### 4.1.3 Validación en `NullRhiDevice`, Stubs Vulkan y Pruebas (`RHI/src/` y `Testing/`)
* **Implementación:** `NullRhiDevice.{h,cpp}` reutiliza `HandlePool.h` para los tres nuevos recursos y valida explícitamente rechazos (dimensiones/formato/tamaño en `UploadTextureData`, `maxAnisotropy` inválido, bindings duplicados o incompatibles en layouts/writes, límites de `128 B` / alineación `4 B` / máscara de etapas en `PushConstants`, y protección contra handles obsoletos). Se añadieron *stubs* mínimos de compilación en `VulkanDevice.{h,cpp}` y `VulkanCommandList.{h,cpp}` para M4-2.
* **Resultado (`10` archivos modificados, `+1133 / -58`):**
  * Windows `Debug` y `Release`: `10/10` suites CTest en `PASS` (`0 warnings` bajo `/W4 /permissive-`, `0.82 s` en Release) incluyendo la ampliación de `IxionRhiNullTests` (`+480` líneas).
  * Build temporal `IXION_HEADLESS_ONLY=ON` (`-DIXION_ENABLE_VULKAN=OFF -DIXION_ENABLE_SHADER_COMPILER=OFF`): `8/8` suites CTest en `PASS` (`0 warnings`, `0.08 s`).
  * `Testing\validate-windows.bat`: `PASS`.
  ### 4.2 Bloque M4-2: Backend Vulkan para Descriptores, Texturas, Push Constants y Depth Buffer (Semana 13 — Parte B)

#### 4.2.1 Extensión de Swapchain para Depth (`RHI/include/` y `RHI/src/Null/`)
* **Archivos modificados:** `RhiTypes.h` (`RhiSwapchainDesc::enableDepth` y `preferredDepthFormat`), `IRhiSwapchain.h` (`GetDepthFormat()`, `HasDepthBuffer()`) y `NullRhiDevice.{h,cpp}`.
* **Comportamiento:** `enableDepth` queda en `false` por defecto para preservar compatibilidad con perfiles 2D/HMI y pruebas existentes; al activarse en `NullRhiSwapchain` expone formato de profundidad y `NullRhiCommandList::BeginRenderPass` rechaza pases con profundidad sobre swapchains sin depth.

#### 4.2.2 Implementación Vulkan real (`RHI/src/Vulkan/`)
* **Archivos modificados:** `VulkanHelpers.h`, `VulkanDevice.{h,cpp}`, `VulkanSwapchain.{h,cpp}` y `VulkanCommandList.{h,cpp}`.
* **Samplers, Texturas y Descriptores:** Feature gating condicional de `samplerAnisotropy` acotado al límite real del dispositivo (`maxAniso=16.0` en RTX 3060 Ti), `UploadTextureData` (mip 0) vía *staging buffer* VMA + `ExecuteImmediateCommands` (`UNDEFINED → TRANSFER_DST_OPTIMAL → SHADER_READ_ONLY_OPTIMAL`), pools generacionales para `VkSampler`, `VkDescriptorSetLayout` y `VkDescriptorSet` sobre `VkDescriptorPool` administrado, y construcción real de `VkPipelineLayout` con descriptores y *push constants*.
* **Depth Buffer TBDR en `VulkanSwapchain`:** Selección de formato con soporte `DEPTH_STENCIL_ATTACHMENT_BIT` (`D32_FLOAT` preferido), imagen de profundidad gestionada por VMA, framebuffers de 2 attachments (`[color, depth]`) recreados limpiamente en cada *resize* y caché `GetOrCreateRenderPass` con `Clear` + `DontCare` por defecto en profundidad.
* **Hallazgo de validación (`VUID-vkCmdPushConstants-offset-01796`):** Al validar `IxionRhiVulkanTests -V` bajo Validation Layers, se detectó que Vulkan exige en `vkCmdPushConstants` incluir todos los bits de etapa de los rangos solapados; se alineó la guarda en `VulkanCommandList.cpp` y `NullRhiDevice.cpp` manteniendo paridad 1:1 entre ambos backends.

#### 4.2.3 Validación automatizada e interactiva (`Testing/`)
* **Pruebas ampliadas:** `Testing/Shaders/rhi_desc_test.{vert,frag}`, `Testing/CMakeLists.txt`, `RhiNullTests.cpp`, `RhiVulkanTests.cpp` y flag `--depth` en `RhiVulkanSandbox.cpp`.
* **Resultados:**
  * Windows `Debug` y `Release`: `10/10` suites CTest en `PASS` (`0 warnings` bajo `/W4 /permissive-`, `0` errores propios de Validation Layers en `IxionRhiVulkanTests -V`).
  * Build temporal `IXION_HEADLESS_ONLY=ON`: `8/8` suites CTest en `PASS` (`0 warnings`) y `0` inclusiones prohibidas en `*/include/`.
  * `Testing\validate-windows.bat`: `PASS`.
  * Regresión manual en ventana: `IxionRhiTriangleSandbox.exe` (`27,492` frames, `liveLeaks=NO`) e `IxionRhiVulkanSandbox.exe --depth` (resizes, minimizado/restauración y cierre limpio con `0` errores de validación y `gpuBytes=0`).

  ### 4.3 Bloque M4-3: Frames-in-Flight, Vendoring (`stb_image` + `cgltf`), Loader glTF 2.0 y `MeshComponent`

#### 4.3.1 Frames-in-Flight en `IRhiSwapchain` (`RHI/`)
* **Archivos modificados:** `RHI/include/ixion/rhi/IRhiSwapchain.h`, `RHI/src/Null/NullRhiDevice.{h,cpp}` y `RHI/src/Vulkan/VulkanSwapchain.h`.
* **Implementación:** Se expusieron `GetCurrentFrameIndex()` y `GetMaxFramesInFlight()` (`kMaxFramesInFlight = 2`), permitiendo rotar buffers uniformes (`CpuToGpu`) y `DescriptorSet` por frame sin carreras CPU/GPU. `NullRhiSwapchain` replica el ciclo `0 → 1 → 0` tras cada `Present` exitoso.

#### 4.3.2 Vendoring *offline* (`third_party/stb`, `third_party/cgltf`) y Datos 3D en `Engine/`
* **Dependencias vendoreadas (Apache 2.0 compatibles — ADR-011):** `third_party/stb/include/stb_image.h` (MIT/Dominio Público, `Ixion::STB`) y `third_party/cgltf/include/cgltf.h` (MIT, `Ixion::CGLTF`) enlazados estrictamente como `PRIVATE` dentro de `Ixion::Engine` y compilados en la unidad aislada `Engine/src/ThirdPartyAssets.cpp` con supresión local de warnings.
* **Archivos creados en `Engine/`:** `MeshData.h` (`Vertex3D` 48 B con `static_assert` ABI, `MeshData`, `ImageData`, `CreateUnitCubeMesh()`), `MeshComponent.h` (`MeshComponent` 36 B desacoplado de RHI/Vulkan), `AssetLoader.h`, `ThirdPartyAssets.cpp` y `AssetLoader.cpp`.
* **Comportamiento:** `CreateUnitCubeMesh()` genera 24 vértices / 36 índices en orden CCW (`[-0.5, 0.5]^3`) con UVs glTF y tangentes ortogonales. `LoadImageFrom*` decodifica RGBA8 con `stbi_set_flip_vertically_on_load(0)` y guardas RAII; `LoadGltfMeshFrom*` valida glTF 2.0, carga buffers, desempaqueta atributos/índices, calcula normales CCW cuando faltan, calcula `localBounds` y resuelve `baseColorTexturePath`.

#### 4.3.3 Validación automatizada (`Testing/`)
* **Pruebas añadidas/ampliadas:** `Testing/Unit/AssetLoaderTests.cpp` (`IxionAssetLoaderTests`, habilitado incluso en `IXION_HEADLESS_ONLY=ON`), pruebas de ciclo `frames-in-flight` en `RhiNullTests.cpp` y `TestPerFrameUboDescriptorPattern` en `RhiVulkanTests.cpp`.
* **Resultados:**
  * Windows `Debug` y `Release`: `11/11` suites CTest en `PASS` (`0 warnings` bajo `/W4 /permissive-`, `0.80 s` en Release) y `0` errores propios de Validation Layers en `IxionRhiVulkanTests -V` (`HasLeaks() == false`, `allocatedGpuBytes == 0`).
  * Build temporal `IXION_HEADLESS_ONLY=ON`: `9/9` suites CTest en `PASS` (`0 warnings`, `0.09 s`), incluyendo `IxionAssetLoaderTests`.
  * `Testing\validate-windows.bat`: `PASS`, con `0` inclusiones prohibidas en cabeceras públicas (`*/include/`).
  ### 4.4 Bloque M4-4: Cámara 3D, Frustum Vulkan y Material Básico

#### 4.4.1 Cámara 3D, Controlador Agnóstico y Frustum (`Engine/`)
* **Archivos creados:** `Engine/include/ixion/engine/Camera.h` y `Engine/src/Camera.cpp`.
* **Implementación:** `Camera` con proyecciones `Perspective` y `Orthographic` sobre `math::PerspectiveVulkan` / `math::OrthographicVulkan` / `math::LookAt` (mano derecha glTF 2.0, `yaw = 0` mirando a `-Z`, *pitch* acotado a `±89°`), `CameraComponent` para `Scene`, y `Frustum::FromViewProjVulkan` (extracción Gribb-Hartmann para profundidad Vulkan `[0, 1]` con `Near = row2` y `Far = row3 - row2`) con pruebas `ContainsPoint` e `IntersectsAABB`.
* **Controlador desacoplado:** `CameraController` (`FreeFly` y `Orbit`) consume `CameraControlInput` sin enlazar `Ixion::Platform`, manteniendo inmunidad a `dt <= 0` y valores no finitos.

#### 4.4.2 Material Básico, Bloques GPU `std140` y Extracción glTF 2.0 (`Engine/`)
* **Archivos creados/modificados:** `Engine/include/ixion/engine/Material.h`, `Engine/src/Material.cpp`, `Engine/include/ixion/engine/AssetLoader.h`, `Engine/src/AssetLoader.cpp` y `Engine/CMakeLists.txt`.
* **Datos y empaquetado:** `MaterialData` con `Sanitize()` (acotando `roughness >= 0.04f` contra singularidad GGX), bitmask `MaterialFlags` (incluyendo `DebugLambert`), bloques `std140` con `alignas(16)` y `static_assert` ABI (`SceneUniformData` `240 B`, `MaterialUniformData` `48 B`, `ObjectPushConstants` `128 B`), `BuildObjectPushConstants` con guarda de matriz singular y generadores CPU RGBA8 (*white*, *flat normal*, *metallic-roughness*, *checkerboard*).
* **AssetLoader:** Parámetro opcional retrocompatible `MaterialData* outMaterial = nullptr` extrayendo factores PBR, emisivo, modo alfa, `doubleSided` y rutas relativas resueltas de texturas desde glTF 2.0.

#### 4.4.3 Validación automatizada (`Testing/`)
* **Pruebas añadidas/ampliadas:** `Testing/Unit/CameraTests.cpp` (`IxionCameraTests`), `Testing/Unit/MaterialTests.cpp` (`IxionMaterialTests`) y prueba de extracción de material glTF 2.0 en `AssetLoaderTests.cpp`.
* **Resultados:**
  * Windows `Debug` y `Release`: `13/13` suites CTest en `PASS` (`0 warnings` bajo `/W4 /permissive-`).
  * Build temporal `IXION_HEADLESS_ONLY=ON`: `11/11` suites CTest en `PASS` (`0 warnings`, `0.11 s`), confirmando `Engine` desacoplado de `Platform` y `RHI`.
  * `Testing\validate-windows.bat`: `PASS` (`0.83 s`) y `0` inclusiones prohibidas en `*/include/`.
  ### 4.5 Bloque M4-5: Shaders PBR Microfacet + Debug Lambert, Escena 3D por `Ixion::RHI` y Captura RenderDoc (Parte A)

#### 4.5.1 Shaders PBR y Cobertura de Regresión SPIR-V 1.6 (`Testing/Shaders/` y `RHI/src/Vulkan/`)
* **Archivos creados/modificados:** `Testing/Shaders/pbr_mesh.vert`, `Testing/Shaders/pbr_mesh.frag`, `Testing/CMakeLists.txt`, `Testing/Unit/RhiVulkanTests.cpp` y `RHI/src/Vulkan/VulkanDevice.cpp`.
* **Sombreado:** Pipeline `Vertex3D` (`48 B`), Set 0 (`SceneUniformData` `240 B` por *frame-in-flight*), Set 1 (`MaterialUniformData` `48 B` + 4 mapas: `baseColor`/`emissive` en `RGBA8_SRGB`, `normal`/`metallicRoughness` en `RGBA8_UNORM`) y `ObjectPushConstants` (`128 B`, etapa `Vertex`). Implementa BRDF microfacet Cook-Torrance (GGX / Smith Schlick-GGX / Fresnel-Schlick + ambiente hemisférico), conmutación en vivo a modo **Debug Lambert** (`MaterialFlags::DebugLambert`), TBN con Gram-Schmidt, `AlphaMask`, `DoubleSided` y *tone mapping* ACES lineal sobre swapchain `BGRA8_SRGB` sin doble gamma.
* **Hallazgo de validación (`VUID-VkShaderModuleCreateInfo-pCode-08740`):** Al compilar `pbr_mesh.frag` (`discard;`) a SPIR-V 1.6 vía `Ixion::ShaderCompiler`, `shaderc` emitió `OpCapability DemoteToHelperInvocation`. Se añadió habilitación condicional de `VkPhysicalDeviceVulkan13Features::shaderDemoteToHelperInvocation` en `VulkanDevice::CreateLogicalDevice` (preservando compatibilidad con Vulkan 1.2) y validación explícita de SPIR-V 1.6 (`--target-env=vulkan1.3`, `word[1] == 0x00010600U`) en `TestPbrPipelineAndMaterialBindings`.

#### 4.5.2 Sandbox 3D Interactivo (`Testing/Manual/RhiMesh3DSandbox.cpp`)
* **Aislamiento:** Cero inclusiones de `<vulkan/vulkan.h>` y cero llamadas `vk*`; toda la gestión gráfica pasa por `IRhiDevice`, `IRhiSwapchain`, `IRhiCommandList` e `Ixion::ShaderCompiler`.
* **Escena y controles:** Escena jerárquica en `Scene` (malla glTF 2.0 o cubo procedural *checkerboard* + satélite metálico hijo con escala no uniforme validando `normalMatrix`), *frustum culling* en CPU, swapchain `BGRA8_SRGB` + depth `D32_FLOAT` (`Clear`/`DontCare`), CLI `--model=`, `--texture=`, `--lambert`, `--freefly`, `--max-frames=`, y conmutación en vivo (`Enter` PBR↔Lambert, `Left`/`Right` Orbit↔FreeFly, `WASD`/ratón).

#### 4.5.3 Resultados de Validación
* **Windows `Debug` y `Release`:** `13/13` suites CTest en `PASS` (`0 warnings` bajo `/W4 /permissive-`, `0` errores propios de Validation Layers en `IxionRhiVulkanTests -V`).
* **Build temporal `IXION_HEADLESS_ONLY=ON`:** `11/11` suites CTest en `PASS` (`0 warnings` C++).
* **`Testing\validate-windows.bat`:** `PASS` (`13/13` Release).
* **Ejecución manual en ventana (`Debug`):** `IxionRhiMesh3DSandbox.exe` validado con *resizes*, cambio Orbit/FreeFly, conmutación PBR/Lambert y corrida de `120` frames cerrando con `liveLeaks=NO | gpuBytes=0` y `0` errores propios de validación; captura de referencia archivada en `docs/captures/rhi-mesh3d-pbr-baseline.rdc`.
### 4.6 Bloque M4-6: Gate Nivel 1 (Windows + ARM64), Gobernanza y Cierre (Parte B)

#### 4.6.1 Actualización del Harness Nivel 1 (`Testing/validate-arm64.bat`)
* **Cambios:** Se amplió el paso `[4/5]` de `Testing/validate-arm64.bat` de `8` a **`11` suites unitarias**, incorporando `IxionAssetLoaderTests`, `IxionCameraTests` e `IxionMaterialTests` bajo emulación `--platform linux/arm64` con `-DIXION_HEADLESS_ONLY=ON -DIXION_ENABLE_VULKAN=OFF -DIXION_ENABLE_SHADER_COMPILER=OFF`.

#### 4.6.2 Resultados del Gate Nivel 1 (`Testing/build-and-validate.bat`)
* **Windows x86_64 (`MSVC 19.44`, Release):** Compilación limpia (`0 warnings`) incluyendo `IxionRhiMesh3DSandbox`, `pbr_mesh.{vert,frag}` (SPIR-V 1.6), `IxionEngine` (`stb_image` + `cgltf` + `Camera` + `Material`) y **`13/13` suites CTest en `PASS`** (`0.91 s`).
* **Linux ARM64 (`GCC 12.2.0`, Release, Headless + NullRHI):** Cross-compile completo (`28/28` pasos con Ninja) con `0 warnings` bajo `-Wall -Wextra -Wpedantic`, confirmando aislamiento de warnings de terceros en `ThirdPartyAssets.cpp` y validez de todos los `static_assert` ABI (`Vertex3D`, `MeshComponent`, `SceneUniformData`, `MaterialUniformData`, `ObjectPushConstants`) en `aarch64`.
* **Binario generado:** `build-arm64/Runtime/IxionRuntime` verificado como `ELF 64-bit LSB pie executable, ARM aarch64` con un tamaño de **`194 KB`** (*not stripped*, apenas `+2 KB` sobre los `192 KB` del Mes 3).
* **Emulación `--platform linux/arm64`:**
  * Las **`11/11` suites unitarias** (`Memory`, `Math`, `Platform`, `Capabilities`, `Concurrency`, `Scene`, `ModuleHost`, `RhiNull`, `AssetLoader`, `Camera`, `Material`) pasaron sin errores.
  * `IxionRuntime --headless --max-frames=5` validado en `--tier=0`, `--tier=1` y `--tier=2`, reportando `NullRhiDevice initialized`, `arch=aarch64`, `OS=Linux`, `IxionSampleModule` cargado, `entities=2`, `telemetrySamples=5` y `memPeak=262144 bytes`.

#### 4.6.3 Gobernanza documental y cierre de hito
* **Apache 2.0 (ADR-011):** `NOTICE.txt` consolidado con las 7 dependencias de terceros (`GLM`, `SDL3`, `EnTT`, `VMA`, `shaderc`, `stb_image` y `cgltf`); cero dependencias GPLv2-only.
* **Higiene de repositorio:** `GEMINI.md` excluido vía `.gitignore` como configuración local de flujo. `docs/Dev_Context.md` actualizado con el grafo del Mes 4 y métricas reales del Gate Nivel 1.
* **Hito sellado:** Mes 4 completado y etiquetado como `v0.0.3-month4-rhi-part2-3d-base`.

### 5.2 Bloque M5-2: Backend Vulkan 1.2/1.3 Completo (Compute, Barreras, Offscreen Passes, Bindless y Timestamps) (Semana 17 — Parte B)

#### 5.2.1 Implementación Vulkan (`RHI/src/Vulkan/`)
* **Archivos modificados:** `VulkanHelpers.h`, `VulkanDevice.{h,cpp}` y `VulkanCommandList.{h,cpp}`.
* **Sondeo y feature gating Vulkan 1.2/1.3:** Sondeo de `VkPhysicalDeviceVulkan12Properties`/`Features` y `timestampValidBits`/`timestampPeriod` en `ProbePhysicalDeviceCapabilities` (`bindless=ON(max=1024)`, `timestamps=ON(period=1.00ns)` en RTX 3060 Ti). Cadena `pNext` dinámica en `CreateLogicalDevice` encadenando `VkPhysicalDeviceVulkan12Features` (Descriptor Indexing) junto a `VkPhysicalDeviceVulkan13Features` (`shaderDemoteToHelperInvocation`, preservando M4-5).
* **Recursos, Subrecursos, Bindless y Timestamps:** `ReadbackBufferData` sobre `GpuToCpu` con `vmaInvalidateAllocation`, texturas `Texture2DArray`/`TextureCube` con caché de `VkImageView` por subrecurso e invalidación automática de `VkFramebuffer` en `DestroyTexture`, pool *bindless* dedicado (`UPDATE_AFTER_BIND_BIT`), `StorageImage` (`IMAGE_VIEW_TYPE_2D_ARRAY` para arrays y cubemaps), samplers de comparación de profundidad, `CreateComputePipeline`, soporte *depth-only* + `VK_DYNAMIC_STATE_DEPTH_BIAS`, cachés offscreen (`GetOrCreateOffscreenRenderPass` / `GetOrCreateOffscreenFramebuffer`) y `VkQueryPool` de timestamps.
* **Comandos (`VulkanCommandList`):** Separación estricta Graphics ↔ Compute, `BeginRenderPass` offscreen con validación de dimensiones por mip, `SetDepthBias`, `BindComputePipeline`, `BindComputeDescriptorSet`, `Dispatch`, `BufferBarrier`, `TextureBarrier`, `FillBuffer`, `CopyBuffer`, `ResetQueryPool` y `WriteTimestamp` (validando *single-bit stage*).

#### 5.2.2 Validación en GPU real (`Testing/`)
* **Shaders y pruebas añadidas:** `Testing/Shaders/rhi_compute_test.comp`, `rhi_bindless_test.{vert,frag}` (SPIR-V 1.6 `--target-env=vulkan1.3`) y dos suites en `RhiVulkanTests.cpp` (`TestComputeBarriersTransfersReadbackAndTimestamps` y `TestOffscreenPassesDepthOnlyBindlessAndInvalidation`).
* **Resultados:**
  * Windows `Debug` y `Release`: `13/13` suites CTest en `PASS`, `0` warnings propios y `0` errores propios de Validation Layers en `IxionRhiVulkanTests -V` (readback bit a bit de 256 elementos + atómico, `HasLeaks() == false`, `allocatedGpuBytes == 0`).
  * Build temporal `IXION_HEADLESS_ONLY=ON`: `11/11` suites en `PASS` (`0` warnings).
  * `Testing\validate-windows.bat`: `PASS` (`13/13` Release); regresión `IxionRhiMesh3DSandbox.exe --max-frames=30` en Debug cerrada con `liveLeaks=NO | gpuBytes=0` y `0` errores de validación.

  ### 5.3 Bloque M5-3: Automatic RenderGraph (`Ixion::Render`) (Semana 18 — Parte A)

#### 5.3.1 Nuevo Módulo Hermano `Engine/Render/` (`Ixion::Render`)
* **Archivos creados/modificados:** `CMakeLists.txt`, `Engine/Render/CMakeLists.txt`, `Engine/Render/include/ixion/render/{RenderGraphTypes,TransientResourcePool,RenderGraph}.h` y `Engine/Render/src/{TransientResourcePool,RenderGraph}.cpp`.
* **Arquitectura:** `IxionRender` (`Ixion::Render`) enlaza `PUBLIC Ixion::Engine Ixion::RHI` y se compila también en `IXION_HEADLESS_ONLY=ON`, preservando `Ixion::Engine` sin dependencias hacia `Platform` ni `RHI`.
* **Pool Transitorio y Compilador DAG:**
  * `TransientResourcePool`: reutilización *cross-frame*, aliasing *intra-frame* por intervalos disjuntos `[firstPass, lastPass]`, purga por inactividad (`evictionFrameThreshold = 4`) y `PurgeUnused()`.
  * `RenderGraph`: handles generacionales de 8 B (`RgTextureHandle`, `RgBufferHandle`), `AddPass` sin asignaciones en *heap* por frame sobre `Core::LinearAllocator`, DAG RAW/WAW/WAR con ordenamiento topológico (Kahn) y detección de ciclos, *Dead-Pass Culling* hacia atrás desde recursos importados / `SetSideEffect(true)`, inferencia TBDR de `LoadOp`/`StoreOp` (`DontCare` en transitorios al final de su vida útil), síntesis automática de `RhiBufferBarrier`/`RhiTextureBarrier` rastreada por recurso físico (aliasing-safe + epílogo `finalLayout`) y recolección de GPU Timestamps por pase (`CollectGpuTimings`).

#### 5.3.2 Validación Automatizada (`Testing/`)
* **Pruebas añadidas:** `Testing/Unit/RenderGraphTests.cpp` (`IxionRenderGraphTests`, 8 grupos sobre `NullRHI` incluyendo 10 frames bajo `MemoryBudget` estricto) y `TestRenderGraphEndToEndVulkan` en `RhiVulkanTests.cpp` (Compute + Dead Pass podado + Graphics Offscreen Bindless + Transfer Readback + GPU Timestamps).
* **Resultados:**
  * Windows `Debug` y `Release`: `14/14` suites CTest en `PASS` (`0` warnings bajo `/W4 /permissive-`).
  * `IxionRhiVulkanTests -V` (RTX 3060 Ti): `executedPasses=3`, `culledPasses=1`, readback exacto, 3 timings GPU válidos (`0.0036–0.0061 ms`), `0` errores propios de Validation Layers, `HasLeaks() == false` y `allocatedGpuBytes == 0`.
  * Build temporal `IXION_HEADLESS_ONLY=ON`: `12/12` suites en `PASS` (`0` warnings); `Testing\validate-windows.bat`: `PASS` (`14/14`); 34 cabeceras públicas auditadas con `0` inclusiones prohibidas.

  ### 5.4 Bloque M5-4: Clustered Forward+ (TBDR-ready) + Z-Prepass IMR/TBDR (Semana 18 — Parte B)

#### 5.4.1 Escalabilidad por Tier y Luces ECS (`Core/` y `Engine/`)
* **Archivos modificados/creados:** `Core/include/ixion/core/Capabilities.h`, `Core/src/Capabilities.cpp`, `Engine/include/ixion/engine/Light.h`, `Engine/src/Light.cpp` y `Engine/CMakeLists.txt`.
* **Implementación:** `TierPolicy` extendido con `clusterGridX/Y/Z` (`8×4×8` Tier 0, `12×8×16` Tier 1, `16×9×24` Tier 2), `shadowMapResolution`, `shadowCascadeCount`, `enableHdr`, `enableBloom` y `enableDepthPrepass` (desactivado automáticamente cuando `gpu.probed && gpu.isTbdr` en Tiers 1/2). `LightComponent` (`Directional`, `Point`, `Spot`) con `Sanitize()`, `GpuLightData` (`64 B` `std430` con `static_assert`) y `CollectSceneLights()` desacoplados de `RHI`/`Platform`.

#### 5.4.2 Clustered Forward+ y Z-Prepass en `Ixion::Render` (`Engine/Render/`)
* **Archivos creados/modificados:** `ClusteredLightSystem.{h,cpp}`, `ForwardPlusPass.{h,cpp}`, `Engine/Render/CMakeLists.txt` (target `IxionRenderShaders`), `RenderGraph.cpp` y 5 shaders SPIR-V 1.6 (`cluster_build.comp`, `cluster_cull.comp`, `depth_prepass.vert`, `forward_plus.{vert,frag}`).
* **Arquitectura:** `ClusteredLightSystem` gestiona buffers y descriptor sets por *frame-in-flight* (`2`) sin llamadas a `UpdateDescriptorSet` por frame en estado estable, caché de frustums (`ClusterBuild` solo ante cambios de proyección/viewport) y secuencia `ClusterBuild → ClusterResetCounter → ClusterLightCull` vía `RenderGraph`. `ForwardPlusPass` orquesta `ZPrepass` (`Less`) + `ForwardPlusOpaque` (`Equal`, `depthWrite=false`) en IMR, u omite `ZPrepass` en TBDR (`Less`, `depthWrite=true`, `StoreOp::DontCare`), incluyendo variantes `doubleSided` y modo debug `ClusterHeatmap`.
* **Nota técnica (`DepthReadOnly`):** Se ajustó `RenderGraph.cpp` para mantener `DepthStencilAttachment` (`readOnly = false`, preservando `writes = false`, `Load` y `DontCare`) y evitar `VUID-vkCmdDrawIndexed-renderPass-02684` contra `VulkanDevice::CreateGraphicsPipeline` sin alterar `RHI/`; si en Fase 2 se requiere muestreo simultáneo del *depth buffer* durante test de profundidad, se añadirá `depthReadOnly` a `RhiGraphicsPipelineDesc`.

#### 5.4.3 Validación Automatizada (`Testing/`)
* **Pruebas añadidas/ampliadas:** `Testing/Unit/CapabilitiesTests.cpp`, `Testing/Unit/LightTests.cpp` (`IxionLightTests`) y `Testing/Unit/ClusteredLightTests.cpp` (`IxionClusteredLightTests`).
* **Resultados:**
  * Windows `Debug` y `Release`: `16/16` suites CTest en `PASS` (`0` warnings propios bajo `/W4 /permissive-`).
  * `IxionClusteredLightTests -V` (RTX 3060 Ti): readback exacto grupos A (`12`), B (`16`), exclusión total C/D (`totalIndices=638`), caché `ClusterBuild` verificado, modos IMR y TBDR con GPU timings válidos, `0` errores propios de Validation Layers, `HasLeaks() == false` y `allocatedGpuBytes == 0`.
  * Build temporal `IXION_HEADLESS_ONLY=ON`: `13/13` suites en `PASS` (`0` warnings); `Testing\validate-windows.bat`: `PASS` (`16/16`); `37` cabeceras públicas auditadas con `0` inclusiones prohibidas.

  ### 5.5 Bloque M5-5: PBR Completo + IBL Compute + Bindless Material Registry (Semana 19 — Parte A)

#### 5.5.1 Imágenes HDR (`.hdr`), Cielo Procedural y AO glTF 2.0 (`Engine/`)
* **Archivos modificados:** `Engine/include/ixion/engine/{MeshData,Material,AssetLoader}.h` y `Engine/src/{Material,AssetLoader}.cpp`.
* **Implementación:** Añadido `HdrImageData` (`RGBA32F` lineal), `LoadHdrImageFromFile` / `LoadHdrImageFromMemory` sobre `stbi_loadf_from_memory` (sin nuevas dependencias externas, con guarda RAII y sanitización finita `>= 0`), generador `CreateProceduralSkyHdrImage(...)`, `MaterialFlags::HasOcclusionMap` (`1 << 7`) y extracción de `occlusion_texture` + `scale` en glTF 2.0 manteniendo `MaterialUniformData` en `48 B`.

#### 5.5.2 Bindless Material Registry, IBL Compute y `ForwardPlusPass` Bindless+IBL (`Engine/Render/`)
* **Archivos creados/modificados:** `BindlessMaterialRegistry.{h,cpp}`, `IblBuilder.{h,cpp}`, `ForwardPlusPass.{h,cpp}`, `Engine/Render/CMakeLists.txt` y 6 shaders SPIR-V 1.6 (`ibl_brdf_lut.comp`, `ibl_equirect_to_cube.comp`, `ibl_irradiance.comp`, `ibl_prefilter.comp`, `forward_plus_pbr_bindless.{vert,frag}`).
* **Arquitectura:**
  * `BindlessMaterialRegistry`: `GpuBindlessMaterialData` (`80 B` `std430`), tabla global `PartiallyBound | UpdateAfterBind` (Set 1 binding 0), SSBO de materiales (binding 1) y 4 texturas *fallback* permanentes en slots `0..3`.
  * `IblBuilder`: precomputación en GPU de `brdfLut` (`R16G16_FLOAT`), `envCubemap`, `irradianceMap` y `prefilteredEnvMap` (`RGBA16_FLOAT` con `DescriptorSet` independiente por mip; verificado `maxLod = VK_LOD_CLAMP_NONE` en `VulkanDevice::CreateSampler` sin modificar `RHI/`).
  * `ForwardPlusPass`: ruta PBR+IBL+Bindless (Set 0 Scene+Clusters, Set 1 Bindless Materials, Set 2 IBL, reservando Set 3 para CSM en M5-6) transportando `materialId` en `normalMatrix[3][0]` dentro de los `128 B` de `ObjectPushConstants`, conservando la ruta clásica como *fallback*.

#### 5.5.3 Validación Automatizada (`Testing/`)
* **Pruebas añadidas/ampliadas:** `AssetLoaderTests.cpp`, `MaterialTests.cpp`, `BindlessMaterialTests.cpp` (`IxionBindlessMaterialTests`) e `IblTests.cpp` (`IxionIblTests`).
* **Resultados:**
  * Windows `Debug` y `Release`: `18/18` suites CTest en `PASS` (`0` warnings bajo `/W4 /permissive-`).
  * `IxionIblTests -V` (RTX 3060 Ti): 4 compute shaders IBL + 5 cubos *bindless* + `UpdateMaterial` (`UpdateAfterBind`) + modos IMR y TBDR con GPU Timestamps válidos, `0` errores propios de Validation Layers, `HasLeaks() == false` y `allocatedGpuBytes == 0`.
  * Build temporal `IXION_HEADLESS_ONLY=ON`: `14/14` suites en `PASS` (`0` warnings); `Testing\validate-windows.bat`: `PASS` (`18/18`); `39` cabeceras públicas auditadas con `0` inclusiones prohibidas.
  ### 5.6 Bloque M5-6: Cascaded Shadow Maps (CSM) + HDR + Bloom + Tonemap ACES (Semana 19 — Parte B)

#### 5.6.1 Subrecursos CSM en `RenderGraph` y `ShadowMapPass` (`Engine/Render/`)
* **Archivos creados/modificados:** `RenderGraph.cpp`, `ShadowMapPass.{h,cpp}`, `ForwardPlusPass.{h,cpp}`, `Engine/Render/CMakeLists.txt`, `shadow_depth.vert` y `forward_plus_pbr_bindless.frag`.
* **Implementación:**
  * `RenderGraph.cpp`: `PhysicalTextureState` rastrea hasta `8` capas por textura (`layerLayouts`, sin *heap*) sintetizando transiciones exactas (`Undefined → DepthStencilAttachment → DepthStencilReadOnly`) entre escrituras por capa (`ShadowCascade0..3`) y lectura `kAllSubresources` en `ForwardPlusOpaque`.
  * `ShadowMapPass`: `GpuShadowData` (`304 B` `std140`), `ShadowDrawPushConstants` (`128 B`), partición práctica PSSM (`ComputeCascadedShadowSplits`), estabilización por texel en espacio luz sobre `math::OrthographicVulkan`, `Texture2DArray` `D32_FLOAT` escalable por `TierPolicy` (`4` cascadas Tier 2, `2` Tier 1, dummy `1×1` inactivo en Tier 0) y `SetDepthBias` dinámico.
  * `ForwardPlusPass`: conexión de **Set 3** (`ShadowUBO` + `sampler2DArrayShadow`) con PCF 3×3 sobre la luz solar directa, modo diagnóstico `debugCascades` y *fallback* interno deshabilitado preservando compatibilidad con M5-5 (`IxionIblTests`).

#### 5.6.2 Post-Procesado HDR: Bloom Compute + Tonemap ACES (`Engine/Render/`)
* **Archivos creados:** `PostProcessPass.{h,cpp}`, `bloom_downsample.comp`, `bloom_upsample.comp` y `tonemap_composite.{vert,frag}`.
* **Implementación:** Cadena de Bloom por Compute Shaders sobre texturas `RGBA16_FLOAT` dedicadas por nivel (`bloomDown[i]` / `bloomUp[i]`, sin *blend state* en RHI): downsample de 13 muestras (Jimenez) con promedio de Karis y umbral *soft-knee*, upsample aditivo tent 3×3, y pase *fullscreen* de composición (`ACES Filmic` / `Reinhard` / `Linear`) con `RhiLoadOp::DontCare` para TBDR, soporte de `Resize()` sin fugas y `0` `UpdateDescriptorSet` en estado estable.

#### 5.6.3 Validación Automatizada (`Testing/`)
* **Pruebas añadidas:** `Testing/Unit/ShadowPostTests.cpp` (`IxionShadowPostTests`, CPU/`NullRHI`) y `Testing/Unit/ShadowPostVulkanTests.cpp` (`IxionShadowPostVulkanTests`, GPU real).
* **Resultados:**
  * Windows `Debug` y `Release`: `20/20` suites CTest en `PASS` (`0` warnings propios bajo `/W4 /permissive-`).
  * `IxionShadowPostVulkanTests -V` (RTX 3060 Ti): tubería completa de `19` pases (CSM `4` cascadas + Clustered Forward+ + Z-Prepass + PBR/IBL/Bindless + Bloom `5` mips + Tonemap ACES), modo TBDR sin Z-Prepass/Bloom, *resizes* dinámicos (`640×360 → 320×180 → 800×450`), GPU Timestamps válidos, `0` errores propios de Validation Layers, `8/8` contadores `RhiResourceStats == 0` y `allocatedGpuBytes == 0`.
  * Build temporal `IXION_HEADLESS_ONLY=ON`: `15/15` suites en `PASS` (`0` warnings); `Testing\validate-windows.bat`: `PASS` (`20/20`); `0` inclusiones prohibidas en cabeceras públicas.

  ### 6.1 Bloque M6-1: Extensión RHI/Platform, Etiquetas RenderDoc, Vendoring Dear ImGui (`docking`) e `ImGuiRhiRenderer` (Parte A)

#### 6.1.1 Extensiones de `Core`, `Platform`, `RHI` y `RenderGraph`
* **`Core` y `Platform`:** Añadido `GpuCapabilities::supportsWireframe`, teclado completo en `KeyCode` + scroll (`AddMouseScroll`) + buffer UTF-8 fijo sin *heap* (`kMaxTextInputBytes = 128`, truncado respetando límites multibyte) en `InputState`, y `SetTextInputEnabled` / `GetContentScale` (`SDL_GetWindowDisplayScale`) en `IWindow`/`SdlWindow`.
* **`RHI` y `RenderGraph`:** Añadidos `RhiBlendMode::Alpha`, `RhiPolygonMode::Line` (con sondeo y habilitación condicional de `fillModeNonSolid` en Vulkan), y `BeginDebugLabel`/`EndDebugLabel` (`vkCmdBeginDebugUtilsLabelEXT`/`vkCmdEndDebugUtilsLabelEXT`), integrados automáticamente por pase en `RenderGraph::Execute()`.

#### 6.1.2 Vendoring Dear ImGui (`1.93.2 WIP`) y Módulo `Editor/` (`Ixion::EditorUI`)
* **Build condicional:** Añadida opción `IXION_BUILD_EDITOR` (desactivada automáticamente en `IXION_HEADLESS_ONLY=ON`) compilando `third_party/imgui` (`Ixion::ImGui`), `IxionEditorShaders` (`Editor/Shaders/imgui.{vert,frag}` con conversión IEC 61966-2-1 `SrgbToLinear`) e `Ixion::EditorUI`.
* **Puente y Renderizador agnósticos:** Implementados `ImGuiPlatformBridge` (`IWindow`/`InputState` → `ImGuiIO`) e `ImGuiRhiRenderer` 100 % sobre `Ixion::RHI` (compatible con `IMGUI_HAS_TEXTURES` / `ImTextureData` en `PrepareFrame`, `RegisterTexture`/`UnregisterTexture`, crecimiento geométrico de VB/IB por *frame-in-flight* y `SetScissor` acotado), con `0` llamadas `vk*` ni inclusiones de Vulkan/SDL3/Win32 en `Editor/`.

#### 6.1.3 Validación Automatizada (`Testing/`)
* **Pruebas y sandbox:** Ampliados `PlatformTests`, `RhiNullTests`, `RhiVulkanTests`; añadidos `IxionImGuiRhiTests` e `IxionImGuiSandbox`.
* **Resultados:** Windows `Debug` y `Release` `22/22 PASS` (`0` warnings `/W4 /permissive-`), `Testing\validate-windows.bat` en `PASS`, build temporal `IXION_HEADLESS_ONLY=ON` `16/16 PASS` sin compilar `third_party/imgui` ni `Editor/`, y smoke tests de `IxionImGuiSandbox.exe --max-frames=15` e `IxionForwardPlusSandbox.exe --max-frames=10` cerrados con `liveLeaks=NO | gpuBytes=0` y `0` errores propios de Validation Layers.

### 6.2 Bloque M6-2: `IxionEditor` Base (Project Wizard `.ixproj`, Module Manager, Hierarchy, Inspector, Viewport Render-to-Texture, Wireframe/Fill y GPU Profiler) (Semana 21 — Parte B)

#### 6.2.1 Wireframe y Edición PBR en Vivo (`Engine/Render/`)
* **Archivos modificados:** `ForwardPlusPass.{h,cpp}` y `ForwardPlusRenderer.{h,cpp}` (`RenderGraph.cpp` auditado sin cambios necesarios al confirmar `dstStage = FragmentShader | ComputeShader` y `dstAccess = ShaderRead` en el epílogo `ShaderReadOnly`).
* **Implementación:** Pipeline *bindless* `m_bindlessWireframePipeline` condicionado a `supportsWireframe` (omitiendo `ZPrepass` en modo *wireframe*), `ForwardPlusFrameConfig::wireframe`, registro CPU `m_materialRecords` y `GetMaterialData`/`UpdateMaterial` preservando los 5 slots de textura vía `UpdateAfterBind`.

#### 6.2.2 Núcleo de Proyectos, Auditoría y Aplicación `IxionEditor` (`Editor/`)
* **`Ixion::EditorCore` (sin ImGui):** `ProjectManifest.{h,cpp}` (formato `.ixproj` en texto plano con 4 plantillas: `Minimal2D`, `Industrial3D`, `TelemetryTwin`, `HeadlessSimulation` y `CreateProjectOnDisk`) y `ModuleAuditor.{h,cpp}` (`AuditModuleRemoval` auditando `Core`, `Render3D`, `CsmShadows`, `BloomHdr`, `IblEnvironment`, `Telemetry` y módulos solo-editor).
* **`IxionEditor.exe`:** Aplicación agnóstica a Vulkan/SDL3 (`EditorApp.{h,cpp}`, `main.cpp`) con DockSpace, Viewport *Render-to-Texture* *double-buffered* (`m_viewportColor[2]` `RGBA8_SRGB`) y *resize* seguro tras `WaitIdle()`, cámara aislada al foco del Viewport, **Scene Hierarchy**, **Inspector** (Transform, Light, Mesh y Material PBR en vivo), **Module Manager** con modal de auditoría, **Project Wizard** y **GPU Profiler** (historial de 120 frames + desglose por pase).

#### 6.2.3 Validación Automatizada (`Testing/`)
* **Pruebas añadidas/ampliadas:** `Testing/Unit/EditorCoreTests.cpp` (`IxionEditorCoreTests`), `ForwardPlusRendererTests.cpp` y `ShadowPostVulkanTests.cpp`.
* **Resultados:** Windows `Debug` y `Release` `23/23 PASS` (`0` warnings `/W4 /permissive-`), `Testing\validate-windows.bat` en `PASS`, build temporal `IXION_HEADLESS_ONLY=ON` `16/16 PASS` (excluyendo `Editor/` y `third_party/imgui/`), smoke tests de `IxionEditor.exe --max-frames=15` y `--wireframe --max-frames=10` cerrados con `liveLeaks=NO | gpuBytes=0` y `0` errores propios de Validation Layers, y auditoría de aislamiento en `0` inclusiones/símbolos prohibidos.
### 6.3 Bloque M6-3: Serialización `.ixscene`, UX del Viewport (`Scene`/`Runtime` + Picking + Docking), Play/Stop (ADR-013) y Split `Editor`/`Runtime` (Semana 22)

#### 6.3.1 Serialización `.ixscene`, Ray-Picking y Subprocesos (`Engine/` y `Platform/`)
* **`Ixion::Engine`:** Añadidos `SceneSerializer.{h,cpp}` (formato texto plano `ixscene_version=1`, soporte UTF-8 BOM, `[scene_meta]`, `primitiveKind`, jerarquía `RelationshipComponent`, `Mesh`, `Light`, `Camera` y `CloneScene`) y `ScenePicking.{h,cpp}` (`ComputeViewportPickRay` en convención Vulkan, `IntersectRayAABB`, `PickEntityByRay` con OBB vía `inverse(worldMatrix)` + proxies de luz/cámara, y `ResolvePrimarySceneCamera`).
* **`Ixion::Platform`:** Añadido `Process.{h,cpp}` (`PlatformProcess` multiplataforma Win32/POSIX con handle opaco, cierre ordenado `WM_CLOSE`/`SIGTERM` + fallback `TerminateProcess`/`SIGKILL`, sin exponer cabeceras de SO).

#### 6.3.2 Split `Editor`/`Runtime` y Ergonomía de `IxionEditor` (`Runtime/` y `Editor/`)
* **`Runtime/`:** `Runtime/CMakeLists.txt` enlaza `Ixion::Render` condicionalmente solo cuando `IXION_ENABLE_VULKAN AND NOT IXION_HEADLESS_ONLY` (cero referencias a `ImGui`/`Editor`). `Runtime/src/main.cpp` soporta `--scene=<.ixscene>` y `--play-session` renderizando la cámara principal vía `ForwardPlusRenderer::RenderToSwapchain` (o pantalla negra con aviso `No Main Camera in Scene`), preservando el flujo `--headless --tier=0|1|2`.
* **`Editor/`:** Añadido `PlaySessionController.{h,cpp}` en `Ixion::EditorCore` (snapshot inmutable y restauración ADR-013); `EditorApp` actualizado con layout inicial `ImGui::DockBuilder` + `View → Reset Layout`, menú contextual con clic derecho en Hierarchy, *ray-picking* con clic izquierdo en Viewport (`Scene`), selector `[ Scene ] [ Runtime ]` con aviso centrado sin cámara principal, sección `Camera` en Inspector, barra `Play`/`Stop` lanzando `IxionRuntime.exe` en ventana aparte, `Save/Load Scene (.ixscene)` y `GPU Profiler` suavizado por EMA.

#### 6.3.3 Validación Automatizada (`Testing/`)
* **Pruebas añadidas/ampliadas:** `SceneSerializerTests.cpp` (`IxionSceneSerializerTests`, siempre activo), `PlatformTests.cpp` (`TestPlatformProcessBasics`) y `EditorCoreTests.cpp` (`TestPlaySessionControllerAdr013`).
* **Resultados:** Windows `Debug` y `Release` `24/24 PASS` (`0` warnings `/W4 /permissive-`), `Testing\validate-windows.bat` en `PASS`, build temporal `IXION_HEADLESS_ONLY=ON` `17/17 PASS` (`Editor/` e `ImGui/` excluidos, `IxionRuntime` sin `Render`/`ImGui` y `--headless --tier=0|1|2` pasando), 3 smoke tests en ventana (`IxionEditor`, `IxionRuntime` con y sin `MainCamera`) con `liveLeaks=NO | gpuBytes=0` y `0` errores propios de Validation Layers, y auditoría de aislamiento en `0` inclusiones/símbolos prohibidos.

### 6.4 Bloque M6-4: `Tools/AssetBaker` v1 (`bc7enc_rdo` + `astcenc`), Mipmaps/ORM, `.ixmesh`/`.ixtex`/`.pak` y Lector `mmap` con *Mip-Skip* (Semana 23)

#### 6.4.1 `MappedFile` (`mmap`), Compresión en `RHI` y Contenedor `.pak` (`Core/`, `RHI/`, `Engine/`, `Engine/Render/`)
* **`Ixion::Core`:** Añadido `MappedFile.{h,cpp}` (RAII Win32 `CreateFileMappingW`/`MapViewOfFile` y POSIX `open`/`fstat`/`mmap`, 0 cabeceras de SO en `.h`) y extendidos `GpuCapabilities` (`supportsBcCompression`, `supportsAstcLdr`) y `TierPolicy` (`maxTextureDimension` `512/1024/4096`, `textureMipSkip`).
* **`Ixion::RHI`:** Añadidos 8 formatos comprimidos (`BC7_SRGB`/`UNORM`, `ASTC_4x4/6x6/8x8_*`), `ComputeTextureMipSizeBytes` e `IRhiDevice::UploadTextureMipData` en `NullRHI` y `Vulkan` (sondeo/activación condicional de `textureCompressionBC`/`textureCompressionASTC_LDR`, rechazo limpio de formatos no soportados y barreras por subrecurso `(mipLevel, arrayLayer)`).
* **`Ixion::Engine` y `Ixion::Render`:** Definidos `PakFormat.h` (PODs ABI con `static_assert`: `IxPakHeader` 32 B, `IxPakEntry` 40 B, `IxMeshHeader` 64 B, `IxTexHeader` 32 B, `IxTexMipDesc` 24 B, FNV-1a 64-bit) y `PakArchive.{h,cpp}` (`PakWriter` alineado a 16 B, `PakArchive` *zero-copy* sobre `MappedFile`, `ComputeMipSkipForTier`); conectados en `ForwardPlusRenderer` mediante `RegisterBakedMesh` y `RegisterBakedTexture`.

#### 6.4.2 Herramienta Offline `Tools/AssetBaker` (`bc7enc_rdo` + `astcenc`)
* **Build condicional (`IXION_BUILD_ASSET_BAKER`, excluido en `IXION_HEADLESS_ONLY=ON`):** Vendoring offline de `third_party/bc7enc_rdo` (`Ixion::Bc7Enc`) y `third_party/astcenc` (estático, sin modificar upstream), aislados como dependencias `PRIVATE` de `Tools/AssetBaker/`.
* **Pipeline offline:** `TextureBaker` (mipmaps en espacio lineal IEC 61966-2-1, renormalización de *normal maps*, empaquetado ORM automático `R=AO/G=Roughness/B=Metallic/A=255`, compresión BC7/ASTC/Raw), `AssetBaker` (`BakeGltfSceneToPak`, `BakeImageFileToPak`) y CLI `IxionAssetBaker.exe` (`--input`, `--output`, `--target`, `--astc-block`, `--max-dim`, `--quality`, `--inspect`).

#### 6.4.3 Validación Automatizada (`Testing/`)
* **Pruebas añadidas/ampliadas:** `PakTests.cpp` (`IxionPakTests`, siempre activo), `AssetBakerTests.cpp` (`IxionAssetBakerTests`, incluyendo render Vulkan E2E desde `.pak` BC7 mapeado por `mmap` con *mip-skip*), `RhiNullTests.cpp` y `RhiVulkanTests.cpp`.
* **Resultados:** Windows `Debug` y `Release` `26/26 PASS` (`0` warnings `/W4 /permissive-`), `Testing\validate-windows.bat` en `PASS`, build temporal `IXION_HEADLESS_ONLY=ON` `18/18 PASS` excluyendo `AssetBaker`/`bc7enc_rdo`/`astcenc`, smoke CLI verificando `BC7_SRGB 16×16 mips=5 (528 B)` y `ASTC_6x6_SRGB 16×16 mips=5 (416 B)`, `0` errores propios de Validation Layers, `HasLeaks() == false`, `allocatedGpuBytes == 0` y auditoría de aislamiento limpia.
### 6.5 Bloque M6-5: Export Pipeline (Win→Win sin Dependencias Externas + Embedded Linux ARM64 con Docker Bajo Demanda — ADR-010) (Semana 24 — Parte A)

#### 6.5.1 Subprocesos Síncronos, `.pak` Autocontenido y Auto-Descubrimiento en `Runtime`
* **`Ixion::Platform`:** Añadidos `PlatformProcess::WaitForExit`, `RunProcessAndWait` (`PATH` + `CREATE_NO_WINDOW` en Win32 / `execvp` en POSIX), `GetCurrentExecutablePath` y `GetCurrentExecutableDirectory` (`0` cabeceras de SO en `Process.h`).
* **`Tools/AssetBaker`, `Ixion::Render` y `Runtime`:** `AssetBaker` empaqueta `manifest.ixbake` determinista (mallas, materiales y rutas de texturas/ORM) más `--embed-scene=` / `--embed-project=` dentro de `.pak`. `ForwardPlusRenderer::UploadBakedPakScene` sube `.ixmesh` y `.ixtex` (BC7/ASTC/RGBA8 con *mip-skip* por tier y fallback seguro) desde `mmap`. `Runtime/src/main.cpp` soporta `--pak=` y auto-descubrimiento relativo a `GetCurrentExecutableDirectory()` (`ixion.cfg`, `assets.pak`, `scene/main.ixscene` o `scene.ixscene`, y `shaders/` local), preservando intacto `--headless --tier=0|1|2 --max-frames=5`.

#### 6.5.2 `ExportPipeline` (ADR-010) y Modal `Export Project` (`Editor/`)
* **`Ixion::EditorCore`:** Implementado `ExportPipeline.{h,cpp}` (`TargetRequiresDocker`, `BuildCMakeFlagsForExport`, `RunExportPreflight` sondeando Docker solo bajo demanda en `EmbeddedLinuxArm64`, y `ExportProject` generando paquetes autocontenidos `WindowsX64` sin Docker, recorte modular de shaders/bake cuando `Render3D` está desactivado, paquetes `EmbeddedLinuxArm64` con ASTC + `run.sh` + `build-arm64-docker.bat`, y `export-manifest.ixexp`).
* **`IxionEditor`:** Añadidos botón `Export`, `File → Export Project...` y modal interactivo con indicador ADR-010 dinámico, `Check Docker Status`, vista de recorte modular y reporte final.

#### 6.5.3 Validación Automatizada (`Testing/`)
* **Pruebas añadidas/ampliadas:** `Testing/Unit/ExportPipelineTests.cpp` (`IxionExportTests`) y `Testing/Unit/PlatformTests.cpp`.
* **Resultados:** Windows `Debug` y `Release` `27/27 PASS` (`0` warnings `/W4 /permissive-`), `Testing\validate-windows.bat` en `PASS`, `IxionExportTests -V` validando la ejecución real del paquete Win→Win exportado (`IxionRuntime.exe --max-frames=10` sin `--scene`/`--pak`, `exit 0`, `0` errores de Validation Layers y `0` fugas), build temporal `IXION_HEADLESS_ONLY=ON` `18/18 PASS` excluyendo `Editor`/`ImGui`/`AssetBaker`/`bc7enc_rdo`/`astcenc`, smoke test de `IxionEditor.exe --max-frames=15` con `liveLeaks=NO | gpuBytes=0` y auditoría de aislamiento en `0` violaciones.
### 6.6 Gate Nivel 1 (Windows + Docker ARM64), Gobernanza y Cierre Oficial de Phase 1 (Semana 24 — Parte B)

#### 6.6.1 Paridad visual en exportación procedural y limpieza de artefactos
* **Corrección previa al cierre:** Se serializó la tabla de materiales (`[material.*]` con `proceduralTexture=checkerboard`) en `.ixscene` y se sincronizó desde `EditorApp` antes de `SaveScene`, `Play` y `ExportProject`, logrando paridad visual 1:1 entre el Editor, la ventana Play y el paquete autocontenido `IxionRuntime.exe` (incluyendo piso *checkerboard*, gradiente metálico/rugosidad y postes emisivos HDR). Se corrigieron guiones UTF-8 en el modal `Export Project` y se excluyeron `imgui.ini` y `exports/` en `.gitignore`.

#### 6.6.2 Resultados del Gate Nivel 1 (`Testing\build-and-validate.bat`)
* **Windows x86_64 (`MSVC 19.44`, Release):** `0` warnings propios y **`27/27`** suites CTest en `PASS` (`3.94 s`), `[IXION WINDOWS GATE] RESULT: PASS`.
* **Linux ARM64 (`GCC 12.2.0`, Release, `IXION_HEADLESS_ONLY=ON`):** Cross-compile completo (`64/64` targets con Ninja) con **`0` warnings** bajo `-Wall -Wextra -Wpedantic`, compilando las nuevas ramas POSIX de `Core/src/MappedFile.cpp` (`mmap`) y `Platform/src/Process.cpp`, excluyendo por completo `Editor/`, `third_party/imgui/`, `Tools/AssetBaker/`, `third_party/bc7enc_rdo/` y `third_party/astcenc/`.
* **Binario generado:** `build-arm64/Runtime/IxionRuntime` confirmado como `ELF 64-bit LSB pie executable, ARM aarch64` con tamaño **`363 KB`** (*not stripped*, libre de `ImGui`, `Ixion::Render` y compresores de texturas).
* **Emulación `--platform linux/arm64`:** **`18/18`** suites unitarias en `PASS` (incluyendo `IxionSceneSerializerTests` e `IxionPakTests` sobre `mmap` en `aarch64`) e `IxionRuntime --headless --max-frames=5` validado en `--tier=0`, `--tier=1` y `--tier=2` (`arch=aarch64`, `entities=2`, `telemetrySamples=5`, `memPeak=262144 bytes`). Resultado final: `# FULL LEVEL-1 HARNESS RESULT: PASS #`.

#### 6.6.3 Gobernanza y Hito Phase 1
* **`NOTICE.txt` (ADR-011):** Añadidas las atribuciones de Dear ImGui (`MIT`), `bc7enc_rdo` (`MIT / Unlicense`) y ARM `astc-encoder` (`Apache 2.0`), manteniendo cero dependencias GPLv2-only.
* **`docs/Dev_Context.md`:** Actualizado integralmente al estado de cierre de Phase 1 (Meses 5 y 6).
* **Hito sellado:** **Phase 1 — Core Engine Foundation** completada y etiquetada como **`v0.0.5-phase1-complete`**.

### 7.1 Bloque M7-1: Vendoring Offline de `meshoptimizer` y Generación de Meshlets + LODs Discretos (Semana 25)

#### 7.1.1 Integración CMake y Estructuras ABI (`third_party/meshoptimizer/`, `Engine/`)
* **Vendoring offline (`CMakeLists.txt`, `Engine/CMakeLists.txt`):** Integrado `third_party/meshoptimizer` (`v1.3`, MIT, `EXCLUDE_FROM_ALL`, siempre activo incluido `IXION_HEADLESS_ONLY=ON`) con opciones upstream en `OFF`, supresión aislada de warnings (`/W0` + `/Gy` en MSVC; `-w` + `-ffunction-sections -fdata-sections` en GCC/Clang, `0` warnings `D9025`) y alias `Ixion::MeshOptimizer` enlazado como `PRIVATE` en `IxionEngine`.
* **Layout `std430` (`Engine/include/ixion/engine/MeshletData.h`):** Definidos `MeshletDescriptor` (`64 B`, `alignas(16)`, offsets verificados `0..48` vía `static_assert`), `MeshLodLevel` (`24 B`), `MeshOptimizeOptions` y `OptimizedMeshData` (`kMaxMeshletVertices = 64`, `kMaxMeshletTriangles = 124`, `kMaxMeshLodLevels = 4`).

#### 7.1.2 Procesador CPU y Validación (`Engine/`, `Testing/`)
* **`MeshOptimizer.{h,cpp}`:** Encapsula `<meshoptimizer.h>` solo en `.cpp`; implementa `BuildOptimizedMesh` (remapeo `Vertex3D`, caché/overdraw/fetch, hasta 4 LODs discretos con `meshopt_simplify` desde LOD0 + `meshopt_simplifyScale`, particionado con `meshopt_buildMeshlets` + `meshopt_optimizeMeshlet` + `meshopt_computeMeshletBounds` y padding a 4 B en `meshletTriangles`), `SelectMeshLodByProjectedError` (con histéresis) y `ValidateOptimizedMeshIntegrity`.
* **Pruebas (`Testing/Unit/MeshletTests.cpp` → `IxionMeshletTests`):** Windows `Debug` y `Release` `28/28 PASS` (`0` warnings), `Testing\validate-windows.bat` en `PASS`, build temporal `IXION_HEADLESS_ONLY=ON` `19/19 PASS` (`IxionRuntime --headless --tier=0|1|2` OK, `memPeak=262144 B`), `UvSphere(32,64)` produciendo 4 LODs (`3968 → 1984 → 992 → 496` tris; `45 / 23 / 13 / 8` meshlets; `242,396 B` GPU) y `UnitCube` en `1 LOD / 1 meshlet / 12 tris`.

### 7.2 Bloque M7-2: Camino PRIMARIO Universal (`vertex → fragment`) con Meshlets, Selección de LOD y Modos Debug (Semana 26)

#### 7.2.1 Shaders, Pases y Pipeline Primario de Meshlets (`Engine/Render/`)
* **Shaders y pases:** Ampliado `ForwardPlusDebugMode` con `MeshletId` y `LodLevel`; añadido `firstIndex` en `ShadowDrawItem` y `ForwardPlusBindlessDrawItem` (respetado en `ShadowCascade0..3`, `ZPrepass`, `ForwardPlusOpaque` y `Wireframe`); añadido `PackObjectPushConstants` (128 B, codificando `lodLevel` y `meshletId` en `normalMatrix[3].yz`) y desempaquetado `fragLodLevel`/`fragMeshletId` en `forward_plus_pbr_bindless.{vert,frag}` con coloreado determinista por meshlet y rampa por LOD (Verde/Amarillo/Naranja/Rojo).
* **`ForwardPlusRenderer`:** Implementado `RegisterOptimizedMesh` subiendo los 5 buffers `GpuOnly` (`vertexBuffer` `Vertex|Storage`, `indexBuffer` ordenado `LOD → Meshlet → Triángulo`, `meshletBuffer`, `meshletVertexBuffer`, `meshletTriangleBuffer`), selección de LOD por entidad con caché de histéresis (`m_entityLodCache`) y `forcedLod`, culling CPU por meshlet (frustum + *backface normal-cone* respetando `doubleSided`, conos degenerados y escalas no uniformes) con coalescencia de rangos contiguos en modos normales, y coherencia exacta entre `ZPrepass` (`Equal`), `ForwardPlusOpaque` y `ShadowMapPass`.

#### 7.2.2 Integración en `IxionEditor`, `ForwardPlusSandbox` y Validación (`Editor/`, `Testing/`)
* **Herramientas interactivas:** Esferas procedurales ampliadas a `CreateUvSphereMesh(24, 48)`, modos `Meshlet ID` / `LOD Level` y popover `LOD/Meshlets` (`Auto/LOD 0..3`, `Meshlet Cull`, `LOD Error`) + telemetría de meshlets/LODs en `GPU Profiler` de `IxionEditor` y flags CLI (`--meshlet-debug`, `--lod-debug`, `--force-lod`, `--no-meshlet-cull`, `--lod-error`) en `ForwardPlusSandbox`.
* **Pruebas y resultados:** Windows `Debug` y `Release` `28/28 PASS` (`0` warnings), `Testing\validate-windows.bat` en `PASS`, build temporal `IXION_HEADLESS_ONLY=ON` `19/19 PASS`, `IxionForwardPlusRendererTests` validando culling (`25/45` meshlets, `10` draws coalescidos vs. `25` en `MeshletId`) y LOD remoto (`farLods=[0/0/0/1]`), `IxionShadowPostVulkanTests` y smoke tests (`IxionEditor`, `IxionForwardPlusSandbox` coalesciendo `191 → 44` draws) cerrando con `liveLeaks=NO | gpuBytes=0`, `0` errores propios de Validation Layers y `0` violaciones de aislamiento.

### 7.3 Bloque M7-3: Camino Oportunista (`VK_EXT_mesh_shader`) y Conmutador en Vivo (Semana 27)

#### 7.3.1 Extensión Opcional en `Ixion::RHI` y Shaders GLSL (`RHI/`, `Engine/Render/`)
* **`Ixion::RHI`:** Añadidos `RhiShaderStage::Task/Mesh`, `RhiShaderStageFlags::Task/Mesh`, `RhiPipelineStageFlags::TaskShader/MeshShader`, `RhiMeshPipelineDesc`, `IRhiDevice::CreateMeshPipeline` e `IRhiCommandList::DrawMeshTasks` en `NullRHI` y `Vulkan`. `VulkanDevice` sondea físicamente `VK_EXT_mesh_shader` (`taskShader && meshShader`, `maxMeshOutputVertices >= 64`, `maxMeshOutputPrimitives >= 124`), habilita condicionalmente `VK_EXT_mesh_shader` + `maintenance4`, resuelve dinámicamente `vkCmdDrawMeshTasksEXT` con degradación segura y construye pipelines mesh con `pVertexInputState = nullptr` y `pInputAssemblyState = nullptr`.
* **`RenderGraph` y Shaders (`19` `.spv` en `IxionRenderShaders`):** Añadido `RgBufferUsage::StorageReadMeshPipeline` y 3 shaders `--target-env=vulkan1.3`: `meshlet_opportunistic.task` (32 hilos/WG, culling de esfera + cono de normales en GPU vía `shared`/`barrier()`/`atomicAdd` y `EmitMeshTasksEXT` uniforme), `meshlet_opportunistic.mesh` (lectura `Vertex3D` por `vec4[3]` sin padding `vec3`, desempaquetado de triángulos `uint[]`, reutilizando el 100 % de `forward_plus_pbr_bindless.frag`) y `meshlet_depth.mesh` (ZPrepass depth-only bit-idéntico bajo `depthCompareOp = Equal`).

#### 7.3.2 Integración en `ForwardPlusRenderer`, `IxionEditor` y Validación (`Engine/Render/`, `Editor/`, `Testing/`)
* **`ForwardPlusPass` y `ForwardPlusRenderer`:** `GpuMeshShaderFrameHeader` (`128 B`), `GpuMeshShaderDrawObject` (`160 B`), `MeshShaderPushConstants` (`16 B`), Set 0 extendido (`bindings 0..9`, manteniendo el límite de 4 Descriptor Sets), pool global unificado de geometría GPU (4 SSBOs `GpuOnly` + SSBO por frame), carga retrocompatible de los 3 `.spv` opcionales y conmutador `GeometryPipelinePath` (`Auto` / `PrimaryVertex` / `OpportunisticMeshShader`) con *fallback* obligatorio cuando `TierPolicy::allowMeshShaders == false` o la GPU no soporta la extensión (ADR-004 / ADR-005).
* **Editor, Sandbox y Pruebas:** Selector `Geometry Path` e indicador `TaskDispatches` en `IxionEditor` (título actualizado a `"Ixion Editor"`) y atajo `M` + flags `--mesh-shader`/`--primary-vertex` en `ForwardPlusSandbox`. Windows `Debug` y `Release` `28/28 PASS` (`0` warnings), `Testing\validate-windows.bat` en `PASS`, build temporal `IXION_HEADLESS_ONLY=ON` `19/19 PASS`, pruebas unitarias `TestMeshShaderPipelineNullRhi`, `TestMeshShaderPipelineVulkan`, `TestMeshShaderOpportunisticAndTierFallbackNullRhi` y frames Vulkan reales (`Pbr+ZPrepass`, `Pbr+TBDR`, `MeshletId`, `LodLevel`, `Wireframe`), smoke tests (`0.359 ms` GPU en PBR, `0.220 ms` en `MeshletId`, `30` `TaskDispatches`, `liveLeaks=NO | gpuBytes=0`, `0` VUID) y auditoría de aislamiento en `0` violaciones.
### 7.4 Bloque M7-4: `.ixmesh` v2 + `Tools/AssetBaker` + `PakArchive` (*Zero-Copy* Meshlets y LODs en `.pak`) (Semana 28 — Parte A)

#### 7.4.1 Formato Binario `.ixmesh` v2 y Carga *Zero-Copy* (`Engine/`, `Engine/Render/`)
* **`PakFormat.h` y `PakArchive.{h,cpp}`:** Definidos `kIxMeshFormatVersionV1/V2`, `IxMeshFlags::HasMeshletsAndLods` e `IxMeshV2ExtHeader` (`64 B`, cabecera combinada `128 B` alineada a `16 B` con `static_assert` ABI). Implementado `PakWriter::BuildOptimizedMeshBlob` (índices `u32` pre-expandidos en orden `LOD → Meshlet → Triángulo`, 6 secciones alineadas a `16 B`) y extendido `PakArchive::ParseMeshView` con retrocompatibilidad v1 y validación v2 *zero-copy* (sin *overflow*, alineación de puntero host a `16 B` para `MeshletDescriptor`, monotonía de `screenError` y suma exacta de triángulos por LOD), con `0` dependencia de `meshoptimizer`.
* **`ForwardPlusRenderer`:** `RegisterBakedMesh` sube `.ixmesh` v2 directo desde `std::span` sobre `mmap` hacia los 5 buffers `GpuOnly` y el pool global de `OpportunisticMeshShader` (eliminando llamadas a `BuildOptimizedMesh` en runtime); `UploadBakedPakScene` acumula métricas `uploadedMeshV2Count`, `uploadedLodCount` y `uploadedMeshletCount`.

#### 7.4.2 `Tools/AssetBaker`, `Runtime` y Validación (`Tools/`, `Runtime/`, `Testing/`)
* **`Tools/AssetBaker`:** Bakeado offline a `.ixmesh` v2 por defecto (`--no-meshlets` para v1, `--max-lods=1..4`), metadatos `mesh.<i>.version/lods/meshlets` en `manifest.ixbake` e inspección `--inspect` detallada (`v2 | verts=1225 tris=2304 lods=4 meshlets=49`).
* **`Runtime/src/main.cpp`:** Flags CLI opcionales en ventana (`--mesh-shader`, `--primary-vertex`, `--meshlet-debug`, `--lod-debug`, `--force-lod=0..3`), telemetría de carga `.pak` v2 e inspección `--headless --pak=` (`pakEntries=2 | meshV2=1 | meshlets=49`), manteniendo intacto `--headless --tier=0|1|2 --max-frames=5`.
* **Pruebas (`PakTests`, `AssetBakerTests`, `ExportPipelineTests`):** Windows `Debug` y `Release` `28/28 PASS` (`0` warnings), `Testing\validate-windows.bat` en `PASS`, build temporal `IXION_HEADLESS_ONLY=ON` `19/19 PASS` (`memPeak=262144 bytes`), GPU real Vulkan validando `.pak` BC7+v2 en `PrimaryVertex` y `OpportunisticMeshShader`, exportación Win→Win (`>= 19` `.spv`) y ARM64 (`ASTC 6×6` + v2) con ejecución real de `IxionRuntime.exe` exportado (`0` errores propios de Validation Layers, `0` fugas) y auditoría de aislamiento en `0` violaciones.
### 7.5 Bloque M7-5: Validación Linux `aarch64` Vulkan Real con `Mesa Lavapipe` en Docker (Ruta A — Semana 28, Parte B)

#### 7.5.1 Vulkan *Headless* (`IXION_ENABLE_VULKAN_HEADLESS`), Portabilidad GCC 12.2 y `ReadbackTextureData` (`RHI/`, `CMake`)
* **Grafo CMake opt-in:** Añadida la opción `IXION_ENABLE_VULKAN_HEADLESS` (default `OFF`) y `IXION_USE_VULKAN` en `CMakeLists.txt`, `RHI/CMakeLists.txt`, `Engine/Render/CMakeLists.txt`, `Runtime/CMakeLists.txt` y `Testing/CMakeLists.txt`, preservando intacto el build clásico *NullRHI* (`IXION_HEADLESS_ONLY=ON -DIXION_ENABLE_VULKAN=OFF`) y haciendo opcional `glslc` durante cross-compile *headless* (recibiendo los 19 `.spv` en tiempo de ejecución vía `--shaders=`).
* **Portabilidad `RHI/src/Vulkan/` y *readback*:** Añadido `IRhiDevice::ReadbackTextureData` en `NullRHI` y `Vulkan` (staging `GpuToCpu` transitorio + `vkCmdCopyImageToBuffer` + restauración de layout + `vmaInvalidateAllocation`, 0 fugas). Protegidas las cabeceras de `vk_mem_alloc.h` y `VK_EXT_mesh_shader` para GCC 12.2 (`-Wall -Wextra -Wpedantic`), corregidos 2 warnings `-Wextra` de casts de bitmasks en `VulkanDevice.cpp`, hechos opcionales `VK_KHR_surface`/`VK_KHR_swapchain` y `VK_IMAGE_LAYOUT_PRESENT_SRC_KHR` bajo `IXION_VULKAN_HEADLESS`, y habilitada puntuación para `VK_PHYSICAL_DEVICE_TYPE_CPU` (`llvmpipe`).

#### 7.5.2 `--builtin-sphere` (`Tools/AssetBaker`), `--offscreen` (`Runtime`) e Infraestructura Ruta A (`docker/arm64-vulkan/`)
* **Generación y ejecución *offscreen*:** Implementado `BakeBuiltinValidationSceneToPak` / `--builtin-sphere` en `Tools/AssetBaker` (esfera `CreateUvSphereMesh(24, 48)` en `.ixmesh` v2 con 4 LODs / 53 meshlets / 2,208 triángulos + textura *checkerboard* `64×64` con 7 mips en `BC7_SRGB` o `ASTC_6x6_SRGB` + `scene/main.ixscene` embebida) y modo `--offscreen` (`--shaders=`, `--width=`, `--height=`, `--output-ppm=`) en `IxionRuntime`.
* **Contenedores Docker Ruta A y diagnóstico resuelto:** Creados `docker/arm64-vulkan/Dockerfile.toolchain` (`ixion/arm64-vulkan-toolchain:0.1`, `debian:bookworm-slim` + `gcc-aarch64-linux-gnu` 12.2 + `libvulkan-dev:arm64`), `docker/arm64-vulkan/Dockerfile.runtime` (`ixion/arm64-vulkan-runtime:0.2`, actualizado de `bookworm-slim` a `debian:trixie-slim` tras confirmar vía `vulkaninfo` que Mesa 22.3 carecía de *descriptor indexing* en Lavapipe) y `Testing/validate-arm64-vulkan.bat` (con limpieza protegida por `if exist`).

#### 7.5.3 Resultados de Validación (Windows + Linux `aarch64` Vulkan / Lavapipe)
* **Windows nativo (`MSVC 19.44`):** `Debug` y `Release` `28/28 PASS` (`0` warnings propios), `Testing\validate-windows.bat` en `PASS`, build temporal *Headless NullRHI* `19/19 PASS` (`memPeak=262144 bytes`) y build temporal *Headless Vulkan Windows* (`IXION_ENABLE_VULKAN_HEADLESS=ON`, sin SDL3/Editor/AssetBaker) en Debug con Validation Layers ON cerrando con `0` errores propios (`PrimaryVertex` `nonBg=2640`, `MeshShader` `nonBg=2661`, `liveLeaks=NO | gpuBytes=0`, PPM `110,607 B`).
* **Cross-compile y ejecución `aarch64` (`Testing\validate-arm64-vulkan.bat`):**
  * Compilación cruzada con **GCC 12.2** (`71/71` targets, `0` warnings) generando `build-arm64-vulkan/Runtime/IxionRuntime` (`ELF 64-bit LSB pie executable, ARM aarch64`, **`1.1 MB`**).
  * Ejecución real bajo `--platform linux/arm64` sobre **`llvmpipe (LLVM 19.1.7, API 1.4.305)`** (`bindless=ON(max=1024)`, `BC=yes`, `ASTC=no`, `meshShader=ON`):
    * `[6a]` Camino **`PrimaryVertex`** (`BC7_SRGB` + `.ixmesh` v2, 3 frames `256×144`): `readback=OK (nonBg=2577, distinct=1681, avgRGB=33.1/39.6/50.5)`, `arm64_lavapipe_frame.ppm` (`110,607 B`), `liveLeaks=NO | gpuBytes=0`.
    * `[6b]` Camino **`MeshShader`** (`VK_EXT_mesh_shader`, `BC7_SRGB` + `.ixmesh` v2, 1 frame): paridad exacta de píxeles (`nonBg=2577, distinct=1681, avgRGB=33.1/39.6/50.5`), `liveLeaks=NO | gpuBytes=0`.
    * `[6c]` Paquete embebido **`ASTC_6x6_SRGB`** + `.ixmesh` v2 (1 frame): degradación segura al slot *fallback* por `ASTC=no` sin errores, `readback=OK (nonBg=7625, distinct=1316)`, `liveLeaks=NO | gpuBytes=0`.
  * Resultado final: **`[IXION ARM64 VULKAN LAVAPIPE GATE] RESULT: PASS`**.

  ### 7.6 Bloque M7-6: Gate Nivel 1 (Windows + Docker ARM64), Gobernanza y Cierre de Stage

#### 7.6.1 Resultados del Gate Nivel 1 (`Testing\build-and-validate.bat`)
* **Actualización del harness:** Incorporada `IxionMeshletTests` al lote emulado de `Testing/validate-arm64.bat` (pasando de `18` a **`19`** suites *headless*).
* **Windows x86_64 (`MSVC 19.44`, Release):** `0` warnings propios y **`28/28`** suites CTest en `PASS` (`11.41 s`), `[IXION WINDOWS GATE] RESULT: PASS`.
* **Linux ARM64 (`GCC 12.2.0`, Release, `IXION_HEADLESS_ONLY=ON`):** Cross-compile con **`0` warnings** bajo `-Wall -Wextra -Wpedantic`, produciendo `build-arm64/Runtime/IxionRuntime` (`ELF 64-bit LSB pie executable, ARM aarch64`) de **`364 KB`** (*not stripped*, solo +1 KB frente a Phase 1; `-Wl,--gc-sections` descarta por completo `meshoptimizer`, `ImGui`, `Ixion::Render` y los compresores de texturas).
* **Emulación `--platform linux/arm64`:** **`19/19`** suites unitarias en `PASS` (incluyendo `IxionMeshletTests` — `Dense UvSphere(32,64): 4 LODs, 90 meshlets, 242,732 B` — e `IxionPakTests` v2 sobre `mmap` en `aarch64`) e `IxionRuntime --headless --max-frames=5` validado en `--tier=0`, `--tier=1` y `--tier=2` (`arch=aarch64`, `entities=2 | telemetrySamples=5 | memPeak=262144 bytes`). Resultado final: **`# FULL LEVEL-1 HARNESS RESULT: PASS #`**.

#### 7.6.2 Gobernanza y Hito
* **`NOTICE.txt` (ADR-011):** Añadida la atribución de `meshoptimizer v1.3` (`MIT License`), manteniendo cero dependencias GPLv2-only.
* **`docs/Dev_Context.md`:** Actualizado integralmente al cierre del Mes 7 (Phase 2).
* **Hito sellado:** **Mes 7 — Pipeline de Geometría Primario y Validación Linux ARM64 Vulkan** completado y etiquetado como **`v0.0.6-month7-meshlets-lods`**.
### 8.1 Bloque M8-1: Extensiones RHI y `RenderGraph` para *GPU-Driven Indirect* y *Hi-Z* (Semana 29 — Parte A)

#### 8.1.1 Contratos RHI Agnósticos, `NullRHI` y Backend `Vulkan` (`RHI/`)
* **Tipos e interfaces (`RhiTypes.h`, `IRhiCommandList.h`, `RhiFactory.cpp`):** Añadido `RhiFormat::R32_FLOAT` (`4 B/px`), estructuras POD ABI-seguras `RhiDrawIndexedIndirectCommand` (`20 B`) y `RhiDrawMeshTasksIndirectCommand` (`12 B`), campo opcional `mipLevelCount` en `RhiDescriptorWrite` (para vistas 1-mip en cadenas Hi-Z sin solapamiento de layouts) y 4 comandos indirectos en `IRhiCommandList` (`DrawIndexedIndirect`, `DrawIndexedIndirectCount`, `DrawMeshTasksIndirect`, `DrawMeshTasksIndirectCount`), reutilizando las primitivas `Indirect`, `FillBuffer`, `CopyBuffer` y `ReadbackBufferData` de Mes 5.
* **`NullRHI` y `Vulkan`:** Habilitado `supportsDrawIndirectCount` en `NullRhiDevice` con validación segura ante desbordamiento y conteo de draws indirectos. En `VulkanDevice`/`VulkanCommandList`: sondeo y activación de `multiDrawIndirect` y `VkPhysicalDeviceVulkan12Features::drawIndirectCount` (`indirectCount=ON, multiDraw=ON` en RTX 3060 Ti), resolución dinámica de `vkCmdDrawMeshTasksIndirect[Count]EXT` bajo `#if defined(VK_EXT_MESH_SHADER_EXTENSION_NAME)`, respaldo seguro de 1 draw cuando falta `multiDrawIndirect`, caché de `VkImageView` por mip en `VulkanTextureEntry::subresourceViews` con limpieza sin fugas y enlace de `D32_FLOAT` (`DepthStencil | Sampled`) como `CombinedImageSampler` en `VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL`.

#### 8.1.2 `RenderGraph` y Validación (`Engine/Render/`, `Testing/`)
* **`RenderGraph`:** Añadidos `RgBufferUsage::IndirectRead`, `TransferRead` y `TransferWrite` con validación por tipo de pase (`Graphics` vs. `Compute`/`Transfer`), y soporte de `DepthStencilReadOnly` hacia `ComputeShader / ShaderRead` para muestrear el depth buffer desde el pase Hi-Z.
* **Pruebas y Gates:** Ampliadas `IxionRhiNullTests` (`TestIndirectDrawAndR32FloatNullRhi`), `IxionRhiVulkanTests` (`TestR32FloatAndIndirectDrawVulkan`: `R32_FLOAT` exacto al bit, vistas por mip + `D32_FLOAT`, y renderizado real `FillBuffer → BufferBarrier → DrawIndexedIndirectCount` validado por `ReadbackTextureData`) e `IxionRenderGraphTests` (`TestGpuDrivenAndHiZBarriers` sobre grafo de 4 pases `ResetCounts → GpuCull → ZPrepass → HiZBuild`). Windows `Debug` y `Release` `28/28 PASS` (`0` warnings), `Testing\validate-windows.bat` en `PASS`, build temporal `IXION_HEADLESS_ONLY=ON` `19/19 PASS`, `0` errores propios de Validation Layers, `allocatedGpuBytes == 0` y auditoría de aislamiento/portabilidad GCC en `0` violaciones.

### 8.3 Bloque M8-3: Pirámide de Profundidad Jerárquica (**Hi-Z**), *Two-Phase Occlusion Culling* y *Freeze Culling Camera* (Semanas 30–31)

#### 8.3.1 `HiZPyramidPass`, `hiz_downsample.comp` y Extensión de `GpuCullingSystem` (`Engine/Render/`)
* **`HiZPyramidPass.{h,cpp}` y `hiz_downsample.comp` (`IxionRenderShaders`: `22 → 23` `.spv`):** Implementada la construcción de pirámides `R32_FLOAT` por *frame-in-flight* (`kMaxHiZMipLevels = 14`, textura fallback `1×1 = 1.0f`, sampler `Nearest + ClampToEdge`, conjuntos 1-mip pre-enlazados) con copia exacta mip 0 (`D32_FLOAT → R32_FLOAT`) y reducción conservadora `max()` con taps extra `3×2 / 2×3 / 3×3` en dimensiones impares dentro de un único pase `Compute` (`HiZBuild`) coherente al 100 % con `RenderGraph`.
* **Occlusion Culling Two-Phase (`GpuCullingSystem.{h,cpp}`, `gpu_cull_meshlets.comp`):** Ampliado `GpuCullParams` a `416 B` (`alignas(16)`) con matrices `prev/curr` y metadatos Hi-Z, conservando `GpuCullStats` en `64 B` exactos (`hiZDisoccludedMeshletCount` y `phase2DrawCount`). Añadidos bindings `8` (`uPrevHiZPyramid`) y `9` (`uCurrHiZPyramid`) con caché por slot, función `IsSphereOccludedByHiZ` (proyección de 8 esquinas en vista + guarda `nearDist <= zNear * 1.05` + 4 muestras `Nearest`) y flujo unificado Fase 1 / Fase 2 (`AddPhase2ToRenderGraph` + `ReadbackPhase2Stats`) con `0` barreras divergentes.
* **Integración IMR / TBDR y *Freeze Culling Camera* (`ForwardPlusPass`, `ForwardPlusRenderer`):** Integrada la secuencia completa en modo **IMR** (`ZPrepass → HiZBuild → GpuCullPhase2 → ZPrepassPhase2 → ForwardPlusOpaque`) y **TBDR** (`ForwardPlusOpaque → HiZBuild → GpuCullPhase2 → ForwardPlusOpaquePhase2`), junto a `enableHiZCulling`, `enableTwoPhaseHiZ`, `freezeCullingCamera` (preservando la pirámide congelada al mover la cámara libre) y telemetría combinada sin *stall*.

#### 8.3.2 Validación (`Testing/Unit/GpuCullTests.cpp`)
* **`IxionGpuCullTests`:** Ampliada con `TestHiZPyramidAndTwoPhaseNullRhi`, `TestHiZPyramidOddResolutionVulkan` (`135×77`, 8 mips, esquina impar `(134, 76)` `cpuMax = gpuMipLast = 0.992992` exacto), `TestHiZOcclusionCullingDeterministicVulkan` (`hiZCulled = 80`, `hiZDisoccluded = 0`, `meanDiff = 0.000000`), `TestHiZTwoPhaseDisocclusionRecoveryVulkan` (`disoccluded = 80`, `phase2Draws = 80`, `meanDiff = 0.000000` en 1 frame en IMR y TBDR) y `TestFreezeCullingCameraVulkan` (`visInst = 21 / hiZCulled = 80` congelado → `visInst = 0 / culledInst = 21` descongelado).
* **Gates:** Windows `Debug` y `Release` `29/29 PASS` (`0` warnings, `23` `.spv`), `Testing\validate-windows.bat` en `PASS`, build temporal `IXION_HEADLESS_ONLY=ON` `20/20 PASS`, `0` errores/VUIDs propios de Validation Layers, `allocatedGpuBytes == 0` y aislamiento intacto.

### 8.4 Bloque M8-4: Escena Industrial `2,048+`, Controles GPU-Driven/Hi-Z y Despacho Indirecto `VK_EXT_mesh_shader` (Semana 31 — Parte B)

#### 8.4.1 Despacho Indirecto `VK_EXT_mesh_shader` y Escena Industrial (`Engine/Render/`)
* **`RenderGraph` y `GpuCullingSystem`:** Añadido `RgBufferUsage::StorageReadGraphics` (`AllGraphics / ShaderRead`) y extendida la barrera de `countAndStatsBuffer` para sincronizar lecturas en `Task/Mesh` bajo Vulkan SyncVal. Reutilizados offsets 8/12 de `GpuCullMeshInfo` (`80 B` intactos) para `globalMeshletVertexOffset` y `globalMeshletTriangleU32Offset`; añadidos buffers de 24 B `m_meshTaskIndirectBuffers[2]` y `m_phase2MeshTaskIndirectBuffers[2]` (Set 0 binding 10, `uint words[6]` con stride exacto `12 B`) emitidos en `gpu_cull_meshlets.comp` mediante `atomicMax` *lock-free* con `0` barreras divergentes. Escalados defaults de capacidad por tier (`Tier2`: `8,192` instancias / `131,072` draws por cubeta; `Tier1/0`: `4,096 / 32,768`).
* **Shaders indirectos (`IxionRenderShaders`: `23 → 26` `.spv`):** Creados `meshlet_indirect.task` (payload compacto `4 B`, `EmitMeshTasksEXT` uniforme), `meshlet_indirect.mesh` y `meshlet_indirect_depth.mesh` reutilizando al 100 % `forward_plus_pbr_bindless.frag`. Integrada la ruta `GeometryPipelinePath::OpportunisticMeshShaderIndirect` en `ForwardPlusPass` (`7` pipelines, `DrawMeshTasksIndirect` en IMR/TBDR/Wireframe/Two-Phase Hi-Z) y `ForwardPlusRenderer` con *fallback* automático seguro (`MeshShaderIndirect → PrimaryVertexGpuDriven → PrimaryVertex`).
* **`IndustrialStressScene.{h,cpp}`:** Constructor reutilizable que genera `2,048` esferas densas multi-LOD (`CreateUvSphereMesh(24, 48)`, 4 LODs / 53 meshlets), `16` muros oclusores de concreto, piso, `4` balizas emisivas HDR, luz solar CSM, cámara principal y `32` luces puntuales (`2,069` mallas / `2,103` entidades totales).

#### 8.4.2 Controles en `IxionEditor`, `ForwardPlusSandbox`, `Runtime` y Validación
* **UI y CLI:** Añadido selector de 5 rutas en `IxionEditor` junto a `Hi-Z Occlusion`, `Two-Phase Hi-Z`, `Freeze Culling Camera` (badge `[CULL FROZEN]`), `Force Indirect Fallback`, menú `Scene` (`Load Industrial Stress (2,048+)` / `Reset Default 5x5 Scene`) y telemetría sin *stall* en `GPU Profiler`. Añadidos flags CLI equivalentes y teclas `M`/`H`/`F` en `ForwardPlusSandbox` y soporte `--gpu-driven` / `--mesh-shader-indirect` / `--hiz` en `IxionRuntime` preservando todos los tokens de `validate-arm64-vulkan.bat`.
* **Pruebas y Gates:** Windows `Debug` (`12.40 s`) y `Release` (`6.71 s`) `29/29 PASS` (`0` warnings, `26` `.spv`); `TestIndirectMeshShaderParityVulkan` con paridad bit-exacta (`meanDiff == 0.000000`) en IMR/TBDR y Hi-Z Two-Phase (`hiZCulled = 77`); `TestIndustrialStressScene2048Vulkan` sobre `2,069` mallas (`visInst = 891`, `frustumCulledInst = 1,178`, `hiZCulled = 4,175 / 4,401`, `overflow = 0`, `indirectDraws = 2/4`); smoke tests en ventana `1280×720` en `1.303 ms` (`PrimaryVertexGpuDriven + Hi-Z`) y `1.295 ms` (`MeshShaderIndirect + Hi-Z`, `hiZ = 4,550 / 5,061`, `gpuLods = [25/6/184/676]`); build temporal `IXION_HEADLESS_ONLY=ON` `20/20 PASS`; `Testing\validate-windows.bat` en `PASS`; `0` errores de Validation Layers/SyncVal y `liveLeaks=NO | gpuBytes=0`.

### 8.5 Bloque M8-5: Benchmark Release RTX 3060 Ti y Validación Linux `aarch64` Vulkan (`Lavapipe`) con GPU-Driven + Hi-Z (Semana 32 — Parte A)

#### 8.5.1 Correcciones previas al Gate y Benchmark Release (`1280×720`, `2,069` mallas, `validation=OFF`)
* **Paridad `Play` y Validation Layers en Release:** `BuildIndustrialStressScene` reutiliza los IDs canónicos de esfera/cubo (`existingSphereMeshAssetId` / `existingCubeMeshAssetId`), sincroniza los materiales industriales en `.ixscene` (`Reconstructed 12 serialized materials`) y `StartPlaySession` propaga los flags activos de geometría/Hi-Z a `IxionRuntime [Play]` (paridad visual 1:1 confirmada en ventana independiente). Se desactivaron las Validation Layers por defecto en `Release` (`NDEBUG`, opt-in vía `--validation`), manteniendo `ON` en `Debug` y en todas las suites unitarias.
* **Portabilidad GCC 12.2:** Refactorizado `GpuCullingSystem::Config` a `GpuCullingConfig` (+ alias `using Config = GpuCullingConfig`) para cumplir la regla estricta de C++20 sobre argumentos por defecto de structs anidados en GCC 12.2.
* **Métricas Release en RTX 3060 Ti (`IxionForwardPlusSandbox --stress-scene`, `2,069` mallas, `2,103` entidades):**
  * `PrimaryVertex` (CPU): `578–589 FPS` (`CPU 1.68–1.73 ms`, `GPU 1.201–1.240 ms`, `972` draws CPU, `4,902/5,125` meshlets, `ZPrepass 0.076 ms`).
  * `PrimaryVertexGpuDriven + Hi-Z (2P)`: `610–640 FPS` (`CPU 1.54–1.64 ms`, `GPU 1.235–1.414 ms`, **`4` indirect draws**, **`343/5,061` meshlets** con `hiZ=4,550` descartados / `-93.2 %`, `GpuCullMeshlets 0.014–0.020 ms`, `HiZBuild 0.044–0.053 ms`, **`ZPrepass 0.012–0.014 ms`** `5.8×` más rápido).
  * `MeshShaderIndirect + Hi-Z (2P)`: `613–631 FPS` (`CPU 1.56–1.61 ms`, `GPU 1.232–1.413 ms`, **`4` indirect mesh dispatches**, **`343/5,061` meshlets**, `ZPrepass 0.014–0.015 ms`).

#### 8.5.2 Validación Linux `aarch64` Vulkan (`Testing\validate-arm64-vulkan.bat`)
* **Cross-compile GCC 12.2 (`IXION_ENABLE_VULKAN_HEADLESS=ON`):** `0` warnings bajo `-Wall -Wextra -Wpedantic`; binario `build-arm64-vulkan/Runtime/IxionRuntime` (`ELF 64-bit LSB pie executable, ARM aarch64`) en **`1.2 MB`** (*not stripped*).
* **Ejecución en `--platform linux/arm64` (`llvmpipe` LLVM 19.1.7, API `1.4.305`, `bindless=ON`, `indirectCount=ON`, `multiDraw=ON`, `meshShader=ON`):**
  * `[6a]` `PrimaryVertex` (`BC7`, 3 frames): `readback=OK (nonBg=2577, distinct=1681, avgRGB=33.1/39.6/50.5)`, `arm64_lavapipe_frame.ppm` (`110,607 B`), `liveLeaks=NO | gpuBytes=0`.
  * `[6b]` `PrimaryVertexGpuDriven + Hi-Z Two-Phase` (`BC7`, 3 frames, 9 mips Hi-Z): **`BIT-EXACT [fc /b OK]`** frente a `[6a]`, `arm64_lavapipe_gpudriven_hiz.ppm` (`110,607 B`), `liveLeaks=NO | gpuBytes=0`.
  * `[6c]` `MeshShaderIndirect + Hi-Z Two-Phase` (`BC7`, 2 frames) y `[6d]` `MeshShader` directo (`BC7`, 1 frame): mismas estadísticas exactas (`nonBg=2577, distinct=1681`), `liveLeaks=NO | gpuBytes=0`.
  * `[6e]` Paquete embebido `ASTC_6x6_SRGB` (`--gpu-driven --hiz`, 2 frames): degradación segura al slot fallback por `ASTC=no`, `readback=OK (nonBg=7625, distinct=1316)`, `liveLeaks=NO | gpuBytes=0`.
  * Resultado final: **`[IXION ARM64 VULKAN LAVAPIPE GATE] RESULT: PASS`**.