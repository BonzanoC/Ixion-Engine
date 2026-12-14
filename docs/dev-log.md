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
### 1.4 Despliegue, Emulación y Validación de Canal (Semana 4)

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