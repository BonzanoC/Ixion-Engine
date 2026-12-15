# Ixion Engine — Roadmap Post-v0.1.0 (Modularidad 2D/3D y `Ixion::EdgeMicro`)

> **Estado del documento:** Hoja de ruta evolutiva (v0.2.0 en adelante).  
> **Regla de contención:** Ningún elemento de este documento amplía ni reemplaza el alcance comprometido para **v0.1.0** (Meses 1–15). Las duraciones indicadas son estimaciones orientativas asumiendo una dedicación de ~8–12 h/semana.

---

## 1. Principio Rector: Composición Modular (*Pay-for-What-You-Use*)

Ixion Engine evoluciona de un motor 3D *embedded-first* hacia un **framework modular componible bajo licencia Apache 2.0**. Cada proyecto selecciona explícitamente qué subsistemas se compilan y enlazan en su ejecutable final, evitando arrastrar dependencias 3D, física o iluminación global en pantallas industriales 2D puras, y extendiendo el mismo protocolo de memoria y telemetría hacia microcontroladores RTOS.

### Perfiles de Composición Objetivo

| Perfil de proyecto | Módulos base obligatorios | Módulos opcionales activados | Módulos excluidos del binario | Hardware objetivo típico |
| :--- | :--- | :--- | :--- | :--- |
| **HMI / 2D Puro** | `Core`, `Platform`, `RHI`, `Render2D`, `HMI` | `Telemetry`, `Audio`, `ModuleHost` | `Render3D`, `Physics`, `XR`, `DDGI`, `Streaming` | CrossControl V710 (Tier 0), paneles industriales ARM/x86 |
| **3D Industrial / Simulador** | `Core`, `Platform`, `RHI`, `Render3D`, `Engine` | `Physics`, `Audio`, `Telemetry`, `Streaming`, `ModuleHost` | `HMI` (si usa UI externa), `XR` (si no requiere visor) | Jetson Orin, CrossControl X1200 (Tier 1), Workstation (Tier 2) |
| **Híbrido 3D + HUD/HMI** | `Core`, `Platform`, `RHI`, `Render3D`, `Render2D` | `HMI`, `Physics`, `Telemetry`, `XR`, `Audio` | Ninguno (o los desactivados por *tier policy*) | Cabinas de maquinaria pesada, teleoperación, gemelos digitales |
| **Nodo ECU / Gateway MCU** | `Ixion::EdgeMicro` (`CoreMicro` + `TelemetryWire`) | `MathMicro`, adaptador opcional hacia **LVGL** | Todo el stack gráfico y de motor (`RHI`, `Platform`, `SDL3`, `EnTT`, `3D`) | STM32F4/H7/U5, ESP32-S3/P4, NXP i.MX RT (FreeRTOS / Zephyr) |

---

## 2. Fases de Evolución

### v0.2.0 — Modularización Estricta, `Render2D` Nativo y Hot-Reload Política A *(Est. Meses 16–19)*

**Objetivo:** Permitir compilar binarios 2D/HMI livianos sin código 3D enlazado, consolidar los *feature gates* por subsistema y mejorar la ergonomía de iteración en C++.

* **Gating modular en CMake y Editor:**
  * Incorporar opciones de compilación explícitas (`IXION_ENABLE_RENDER_2D`, `IXION_ENABLE_RENDER_3D`, `IXION_ENABLE_HMI`, `IXION_ENABLE_PHYSICS`, `IXION_ENABLE_AUDIO`, `IXION_ENABLE_TELEMETRY`, `IXION_ENABLE_XR`).
  * Exponer *presets* de proyecto y exportación en el editor ("2D Embedded", "3D Industrial", "Híbrido") que generen únicamente las dependencias seleccionadas.
* **Módulo `Ixion::Render2D` (desacoplado de 3D):**
  * Renderer 2D por lotes (*batched quads*, sprites, atlas de texturas, ordenamiento por capas Z y *clipping/scissor*) construido directamente sobre `Ixion::RHI` (Vulkan y GLES 3.1), sin dependencia alguna hacia `Render3D`, Jolt ni DDGI.
* **Base de `Ixion::HMI`:**
  * Primitivas vectoriales aceleradas por GPU para instrumentación industrial (arcos, barras, agujas, gráficas de series temporales) y renderizado de texto nítido mediante *MSDF* (*Multi-channel Signed Distance Fields*) con presupuesto de memoria estático por frame.
* **Hot-Reload Política A (ADR-013):**
  * Detección de cambios en módulos de usuario C++ con *auto-stop* y recompilación automática desde el editor.
* **Cierre de hardware diferido (si quedó fuera de v0.1.0):**
  * Consolidación del backend GLES 3.1 / Tier 0 (V710) y soporte opcional de gama alta para Meta Quest 3.

---

### v0.3.0 — `Ixion::EdgeMicro` (Companion SDK) y HMI Avanzado *(Est. Meses 20–24)*

**Objetivo:** Extender las primitivas deterministas y el protocolo binario de telemetría de Ixion hacia microcontroladores RTOS sin reinventar un motor gráfico 2D para MCUs, y madurar el flujo visual de pantallas 2D.

* **Target `Ixion::EdgeMicro` (Companion SDK):**
  * Paquete independiente y totalmente desacoplado de 3D, `RHI`, `Platform`, `SDL3` y `EnTT`.
  * Compilable en modo embebido estricto (`-fno-exceptions -fno-rtti`), sin asignaciones dinámicas obligatorias ni dependencia de librerías pesadas de sistema operativo.
  * Submódulos incluidos:
    * `CoreMicro`: tipos fijos, allocators deterministas sobre buffers estáticos (`Linear`, `Stack`, `Pool`), `MemoryBudget` y `SpscRingBuffer` seguro para comunicación interrupción (ISR) ↔ tarea RTOS.
    * `TelemetryWire`: estructuras empaquetadas y codecs CAN / CANopen CiA 301 / UDP compartidos byte a byte entre el firmware del MCU y el runtime de Ixion Engine.
    * `MathMicro` *(opcional)*: utilidades vectoriales/escalares básicas en `float` pensadas para FPU de hardware.
* **Integración RTOS y puente hacia LVGL:**
  * Plantillas de integración CMake/Kconfig para **FreeRTOS** y **Zephyr** orientadas a STM32 (Cortex-M), ESP32-S3/P4 (ESP-IDF) y NXP i.MX RT.
  * Ejemplo de arquitectura asimétrica industrial: nodo MCU leyendo sensores/bus CAN y actualizando una pantalla auxiliar en **LVGL** (licencia MIT) mientras transmite telemetría a un nodo MPU con Ixion Engine (Tier 0/1/2).
* **Editor 2D / HMI y Data-Binding sin *heap*:**
  * Vista ortográfica 2D dedicada en el editor, sistema de anclajes y *layouts* responsivos para distintas resoluciones industriales.
  * Enlace directo (*data-binding*) entre canales del `SpscRingBuffer` (ej. RPM, temperatura, presión hidráulica) y elementos HMI 2D.
* **Hot-Reload Política B *(aspiracional, ADR-013)*:**
  * Recarga dinámica de módulos (`.dll` / `.so`) con preservación del estado persistente en `EngineContext`/`Scene`, sujeta a validación de complejidad y estabilidad de ABI.

---

### v0.4.0+ — Ecosistema de Módulos, ABI Estable y Expansión *(Est. Meses 25+)*

**Objetivo:** Facilitar la distribución de extensiones verticales de terceros y optimizar los artefactos finales de despliegue.

* **Contrato estable de plugins sobre `ModuleHost`:** Estabilización de la ABI para distribuir módulos reutilizables de industria (ej. paquetes de simbología ISO para maquinaria pesada, extensiones SAE J1939 o puentes ROS 2 / DDS).
* **Asset Baker modular:** Empaquetado `.pak` selectivo que omite automáticamente shaders PBR, *meshlets* y mapas IBL cuando el perfil de exportación es 2D puro.
* **Expansión opcional de Eje 1:** Evaluación de soporte para el editor en macOS (vía MoltenVK) según demanda real, manteniendo Windows y Linux como plataformas primarias.

---

## 3. Fronteras a Respetar Desde v0.1.0 (Sin Coste Extra Hoy)

Para habilitar esta evolución sin reestructuraciones costosas al cerrar el Mes 15, el desarrollo actual de v0.1.0 mantiene cuatro reglas ligeras de higiene:

1. **Aislamiento implícito de `CoreMicro`:** Conservar las cabeceras deterministas de `Core` (`Types.h`, `Allocator.h`, `Linear/Stack/PoolAllocator`, `MemoryBudget`, `SpscRingBuffer.h`, `MathTypes.h`) libres de dependencias hacia `std::thread`, `std::ifstream`, `windows.h` o excepciones, permitiendo extraer `Ixion::EdgeMicro` en v0.3.0 reutilizando el mismo código fuente.
2. **RHI agnóstico a la dimensionalidad (Mes 3):** `Ixion::RHI` expone únicamente primitivas de GPU (`Device`, `Swapchain`, `CommandList`, `Buffer`, `Texture`, `Pipeline`), sin conocer conceptos de escena 3D, para que `Render2D` y `Render3D` convivan como clientes pares.
3. **Frontera de estado en `ModuleHost` (ADR-013):** Todo estado persistente de aplicación (tanto en simulaciones 3D como en futuros tableros 2D/HMI) vive del lado del motor (`EngineContext` / `Scene`), nunca como estado global dentro del módulo de usuario.
4. **Higiene de licencias (ADR-011):** Mantener estrictamente dependencias compatibles con Apache 2.0 (MIT, BSD, zlib), prohibiendo dependencias GPLv2-only en cualquier módulo futuro.

---

## 4. No-Objetivos Explícitos (*Out of Scope*)

* **Sin "Tier -1 gráfico" propio para MCUs:** Ixion no implementará un motor de rasterizado 2D por software ni drivers propietarios de pantalla para microcontroladores (DMA2D, NeoChrom, PXP, VGLite, SPI). Para pantallas directamente conectadas a MCUs con FreeRTOS/Zephyr, la ruta recomendada es combinar `Ixion::EdgeMicro` con **LVGL**.
* **Sin dependencias ocultas en perfiles 2D:** Un proyecto configurado como 2D/HMI puro no debe enlazar física 3D, *meshlets*, OpenXR ni pipelines de iluminación global.