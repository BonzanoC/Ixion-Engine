# Ixion Engine

**Ixion** is an open-source, **embedded-first C++ graphics engine and modular programmable framework** engineered to scale from constrained industrial HMIs to full-featured 3D workstations and XR devices.

Designed around strict runtime hardware capability detection and modular compilation, Ixion allows developers to author 2D, 2.5D, and modern 3D applications in C++ while stripping away unnecessary overhead for resource-constrained targets.

---

## Core Philosophy & Axioms

* **Native C++ Library + Pre-built Editor (Model A):** Users download a pre-compiled visual editor (Windows/Linux), author their application logic as decoupled C++ modules, and compile directly against the Ixion framework—no bloated intermediate runtime.
* **Zero Hidden Dependencies:** Ixion builds and runs natively using only a standard C++ toolchain (Visual Studio / MSVC on Windows; GCC / Clang on Linux). **Docker is required exclusively when cross-compiling for ARM / embedded Linux targets.**
* **Reload-Ready Module Boundary:** User logic lives inside isolated modules implementing fixed engine interfaces (`ModuleHost`), keeping persistent state strictly on the engine side to support future hot-reload without project restructuring.
* **Traditional Pipeline First, Hardware Extensions Opportunistic:** Built on a reliable `vertex -> fragment` pipeline with compute-driven GPU culling and discrete meshlet LODs, enabling mesh shaders only when exposed by the target silicon.
* **Clean-Room IP Hygiene:** Every subsystem—including industrial CAN/CANopen telemetry—is engineered from scratch against open specifications without third-party proprietary artifacts.

---

## 3-Tier Hardware Scalability

Ixion probes platform capabilities at runtime (and supports config-forced profiles for deterministic testing) to adapt rendering features, memory budgets, and pipelines to the target hardware:

| Tier | Target Profile | Graphics Backend | Capabilities & Workload | Reference Hardware |
| :--- | :--- | :--- | :--- | :--- |
| **Tier 0** | Constrained Embedded / HMI | **OpenGL ES 3.1** (Scoped) | Lightweight 2D/2.5D UI, strict memory budgets, industrial telemetry | CrossControl V710 (i.MX8 / Vivante, 1 GB RAM) |
| **Tier 1** | Industrial 3D / Edge ARM & x86 | **Vulkan 1.2 / 1.3** | Full 3D engine: Clustered Forward+, PBR, GPU culling, meshlets, DDGI, OpenXR | CrossControl X1200 (Intel UHD), NVIDIA Jetson Orin, Meta Quest 2 (Adreno) |
| **Tier 2** | Development Workstation | **Vulkan 1.2 / 1.3** | Full engine + Visual Editor, Asset Baker, profiling & validation tools | Desktop Windows / Linux (RTX-class GPU) |

---

## Architecture Overview

```mermaid
flowchart TD
    Editor["<b>EDITOR</b> (Pre-built Win/Linux) / <b>RUNTIME</b> (Clean Target Exe)<br/>Scene Tree · Inspector · Viewport · Play/Stop Scene Isolation"]
    Host["<b>MODULE HOST</b><br/>Decoupled User C++ Modules · Fixed ABI · Engine-Owned Persistent State"]
    Engine["<b>ENGINE</b><br/>• Tier Policy & Runtime Capability Detection<br/>• ECS (EnTT) & Data-Oriented Scene Graph<br/>• Render: Clustered Forward+, PBR, IBL, DDGI [Tier 1/2]<br/>• Geometry: Vertex→Fragment + Meshlets + Compute Hi-Z<br/>• HMI / 2.5D Renderer [Tier 0] · OpenXR Multiview<br/>• Scalability (Uber Shaders, Dynamic Resolution)<br/>• Jobs (enkiTS) · Streaming (io_uring) · Audio (miniaudio) · Physics (Jolt)<br/>• Telemetry: SocketCAN + CANopen (CiA 301) + UDP"]
    RHI["<b>RHI</b><br/>Vulkan 1.2/1.3 + VMA [Primary] · OpenGL ES 3.1 [Tier 0]"]
    Core["<b>CORE</b><br/>Custom Allocators · SIMD Math · Lock-Free Queues · Capability Probing"]
    Platform["<b>PLATFORM / WSI-HAL</b><br/>Win32 · Wayland / X11 / DRM · Android NDK / OpenXR"]

    Editor --> Host --> Engine --> RHI --> Core --> Platform
```

### Repository Structure

```text
Ixion-Engine/
├── Core/         Custom allocators, math (GLM/SIMD), lock-free SPSC queues, capability probing
├── RHI/          Hardware-agnostic abstraction (Vulkan primary backend, GLES 3.1 Tier 0)
├── Engine/       ECS, Clustered Forward+, PBR, meshlets, GPU culling, DDGI, audio, physics, CAN
├── ModuleHost/   User logic module loader and reload-safe boundary
├── Platform/     Windowing & OS abstraction (Win32, Wayland/X11/DRM, Android NDK/OpenXR)
├── Editor/       ImGui-based visual editor with Play/Stop scene isolation
├── Runtime/      Clean, zero-instrumentation entry point for exported targets
├── Tools/        CLI Asset Baker (.pak, ASTC/BC7 texture compression, meshlet generation)
├── Testing/      Level 1 validation harness (aarch64 emulation, tier-forcing, memory-budget gates)
├── docker/       Hermetic cross-compilation containers (used only for embedded ARM exports)
├── docs/         Architecture Decision Records (ADRs), dev-logs, and benchmarks
└── third_party/  Permissive dependencies only (Apache 2.0 / MIT / BSD / zlib)
```

---

## Platform Support

| Axis | Windows | Linux (x86_64) | Linux Embedded (ARM64) | Android / OpenXR | macOS |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **Ixion Editor (Authoring)** | Priority 1 | Secondary | — | — | Out of scope |
| **Ixion Export Target** | Native (No deps) | Native (No deps) | Cross-compile (Docker) | Native NDK | Out of scope |

---

## Getting Started

### Prerequisites

* **Windows:** Visual Studio 2022 (MSVC C++20 toolchain) + CMake 3.24+ + Vulkan SDK.
* **Linux:** GCC 12+ or Clang 15+ + CMake 3.24+ + Vulkan SDK / Mesa headers.
* **Embedded Cross-Compilation (Optional):** Docker (required *only* when exporting to ARM/embedded targets).

### Building from Source

```bash
git clone https://github.com
cd Ixion-Engine

# Configure and build Editor + Engine
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
```

---

## Project Status & Roadmap

Ixion is currently in active development toward **v0.1.0**, following a strict *host-first, deploy-last* validation methodology backed by Architecture Decision Records (`docs/decisions/`):

* [x] **Phase 0:** Core Vulkan foundations, sync model validation, ADRs (001–013), and hermetic `aarch64` cross-compile pipeline.
* [x] **Phase 1 (Core Engine):** Custom allocators, runtime capability detection, `ModuleHost` boundary, Vulkan RHI, glTF loader, PBR + IBL, and Clustered Forward+ rendering.
* [ ] **Phase 1 (Tooling):** Visual Editor (Play/Stop scene isolation), Asset Baker (`.pak`, ASTC/BC7), and one-click target export.
* [ ] **Phase 2 (Embedded & GPU-Driven):** Meshlets + discrete LODs (`meshoptimizer`), compute Hi-Z occlusion culling, Dynamic Resolution Scaling, OpenXR multiview, `io_uring` streaming, and clean-room SocketCAN/CANopen telemetry.
* [ ] **Phase 3 (Specialization & v0.1.0):** DDGI, scoped OpenGL ES 3.1 backend (Tier 0), cross-device hardware benchmark matrix, and pre-built Editor releases.

---

## License

Ixion is licensed under the **Apache License 2.0**. See [`LICENSE`](LICENSE) and [`NOTICE`](NOTICE) for details. All third-party dependencies strictly adhere to permissive licenses (`Apache 2.0`, `MIT`, `BSD`, `zlib`).
