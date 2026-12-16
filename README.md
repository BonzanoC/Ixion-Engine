# Ixion-Engine
Ixion is an open-source, embedded-first C++ graphics engine and modular programmable framework engineered to scale from constrained industrial HMIs to full-featured 3D workstations and XR devices.
Designed around strict hardware capability detection and modular compilation, Ixion allows developers to author 2D, 2.5D, and modern 3D applications in C++ while stripping away unnecessary overhead for resource-constrained targets.

Core Philosophy & Axioms

• Native C++ Library + Pre-built Editor (Model A): Users download a pre-compiled visual editor (Windows/Linux), author their application logic as decoupled C++ modules, and compile directly against the Ixion framework. No bloated intermediate runtime.
• Zero Hidden Dependencies: Ixion runs natively using only a standard C++ toolchain (Visual Studio / MSVC on Windows; GCC / Clang on Linux). Docker is required exclusively when cross-compiling for ARM / embedded Linux targets.
• Reload-Ready Module Boundary: User logic lives inside isolated modules implementing fixed engine interfaces (ModuleHost), keeping persistent state strictly on the engine side.
• Traditional Pipeline First, Hardware Extensions Opportunistic: Built on a reliable vertex -> fragment pipeline with compute-driven GPU culling and discrete meshlet LODs, enabling mesh shaders only when exposed by the target silicon.
• Clean-Room IP Hygiene: Every subsystem—including industrial CAN/CANopen telemetry—is built from scratch against open specifications without third-party proprietary artifacts.

Architecture Overview
<img width="566" height="492" alt="diagram" src="https://github.com/user-attachments/assets/0802c8c6-5fac-45e3-a6e7-80de561639b5" />
<svg class="dark " xmlns="http://www.w3.org/2000/svg" viewBox="0 0 565.5 492" width="565.5" height="492" id="mcdf822__root" data-diagram-type="ascii">
  <style data-mercat-style="universal">.mercat text{font-family:'Google Sans',Roboto,Arial,sans-serif;fill:var(--m-text);dominant-baseline:central}.mercat .m-node .m-shape{fill:var(--m-node-fill);stroke:var(--m-node-stroke);stroke-width:1.5px}.mercat .t-heading{font-size:14px;font-weight:600}.mercat .t-label{font-size:13px;font-weight:500}</style>
  <style data-mercat-style="theme-light">#mcdf822__root{--m-text:#1f1f1f;--m-node-fill:#f8f9fa;--m-node-stroke:#747775}</style>
  <style data-mercat-style="theme-dark">#mcdf822__root.dark{--m-text:#e3e3e3;--m-node-fill:#2d2e30;--m-node-stroke:#8e918f}</style>
  <style data-mercat-style="type">#mcdf822__root .outer-box{fill:var(--m-text);stroke:var(--m-node-stroke);stroke-width:1.75px;fill-opacity:0.06}#mcdf822__root .header-text{fill:var(--m-text);font-size:14px;font-weight:600;white-space:pre}#mcdf822__root .label-text{fill:var(--m-text);font-size:13px;font-weight:500;white-space:pre}#mcdf822__root .divider-line{fill:none;stroke:var(--m-node-stroke);stroke-width:1px;stroke-opacity:0.75}</style>
  <style data-mercat-style="diagram">#mcdf822__root text{font-family:Google Sans Mono, Roboto Mono, monospace}</style>
  <g class="mercat mercat-ascii">
    <g class="m-node shape outer cluster" id="mcdf822__node__n0" data-role="step">
      <rect x="15" y="15" width="535.5" height="462" class="m-shape outer-box"/>
      <line x1="15" y1="81" x2="550.5" y2="81" class="m-path divider-line"/>
      <line x1="15" y1="125" x2="550.5" y2="125" class="m-path divider-line"/>
      <line x1="15" y1="345" x2="550.5" y2="345" class="m-path divider-line"/>
      <line x1="15" y1="389" x2="550.5" y2="389" class="m-path divider-line"/>
      <line x1="15" y1="433" x2="550.5" y2="433" class="m-path divider-line"/>
      <text x="40.5" y="37" class="m-label t-heading header-text" text-anchor="start">EDITOR (Pre-built Win/Linux) / RUNTIME (Clean Target Exe)</text>
      <text x="40.5" y="59" class="m-label t-heading header-text" text-anchor="start">Scene Tree · Inspector · Viewport · Play/Stop Isolation</text>
      <text x="40.5" y="103" class="m-label t-label label-text" text-anchor="start">MODULE HOST  (Decoupled User C++ Modules · Fixed ABI)</text>
      <text x="40.5" y="147" class="m-label t-label label-text" text-anchor="start">ENGINE</text>
      <text x="40.5" y="169" class="m-label t-label label-text" text-anchor="start">├── Tier Policy &amp; Runtime Capability Detection</text>
      <text x="40.5" y="191" class="m-label t-label label-text" text-anchor="start">├── ECS (EnTT) &amp; Data-Oriented Scene Graph</text>
      <text x="40.5" y="213" class="m-label t-label label-text" text-anchor="start">├── Render: Clustered Forward+, PBR, IBL, DDGI [Tier 1/2]</text>
      <text x="40.5" y="235" class="m-label t-label label-text" text-anchor="start">├── Geometry: Vertex→Fragment + Meshlets + Compute Hi-Z</text>
      <text x="40.5" y="257" class="m-label t-label label-text" text-anchor="start">├── HMI / 2.5D Renderer [Tier 0] · OpenXR Multiview</text>
      <text x="40.5" y="279" class="m-label t-label label-text" text-anchor="start">├── Scalability (Uber Shaders, Dynamic Resolution)</text>
      <text x="40.5" y="301" class="m-label t-label label-text" text-anchor="start">├── Jobs (enkiTS) · Streaming (io_uring) · Audio · Physics</text>
      <text x="40.5" y="323" class="m-label t-label label-text" text-anchor="start">└── Telemetry: SocketCAN + CANopen (CiA 301) + UDP</text>
      <text x="40.5" y="367" class="m-label t-label label-text" text-anchor="start">RHI: Vulkan 1.2/1.3 + VMA [Primary]  ·  GLES 3.1 [Tier 0]</text>
      <text x="40.5" y="411" class="m-label t-label label-text" text-anchor="start">CORE: Custom Allocators, SIMD Math, Lock-Free Queues</text>
      <text x="40.5" y="455" class="m-label t-label label-text" text-anchor="start">PLATFORM / WSI-HAL: Win32 · Wayland/X11/DRM · Android/XR</text>
    </g>
  </g>
</svg>


Getting Started

Prerequisites

• Windows: Visual Studio 2022 (MSVC C++20 toolchain) + CMake 3.24+ + Vulkan SDK.
• Linux: GCC 12+ or Clang 15+ + CMake 3.24+ + Vulkan SDK / Mesa headers.
• Embedded Cross-Compilation (Optional): Docker (required only when exporting to ARM/embedded targets).

