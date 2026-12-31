# System Architecture

## Overview

**Direct 5D Viewer** renders multi-dimensional microscopy datasets across 5 dimensions—**X, Y, Z** (spatial), **Channel** (C), and **Time** (T)—combined with interactive 3D polygon overlays. It separates the portable C++20 GPU renderer (`D3dLib`), the platform windowing layer (`D3dWindow`), and host frontends (`Mex` for MATLAB, `Python` for `direct5d`, `Standalone` for a native executable).

`D3dLib`, `D3dWindow`, and `StandaloneApp` hold **zero global or mutable static state**: every viewer instance is self-contained inside a `ViewerContext` paired with an optional `WindowContext`, so multiple viewers can coexist safely in a single process.

```text
+--------------------+  +------------------------+  +--------------------------+
| MATLAB (+D3d)      |  | Python (direct5d)      |  | StandaloneApp            |
| UI & Scripting     |  | Offscreen nanobind     |  | Local ViewerContext +    |
+---------+----------+  +-----------+------------+  | WindowContext / MacWin   |
          |                         |               +------------+-------------+
+---------v----------+              |                            |
| MEX Bridge         |              |                            |
| MexSession (C ABI) |              |                            |
+---------+----------+              |                            |
          |   Per-Instance Queues   |                            |
          |   (msgQueueToDirectX / msgQueueToMex)                |
+---------v-------------------------v----------------------------v-------------+
|             Window Layer (src/c/D3dWindow)  [optional for offscreen]         |
|  Win32: WindowContext (GWLP_USERDATA), event-driven messageLoop, wake event  |
|  macOS: MacWindow (Cocoa NSWindow + CAMetalLayer)                            |
+-----------------------------------+------------------------------------------+
                                    |
+-----------------------------------v------------------------------------------+
|                Portable C++20 Engine Core (src/c/D3dLib)                     |
|  ViewerContext, Renderer, RootSceneNode, VolumeInfo, Camera, MeshPrimitive,  |
|  Material, VertexLayout, TextRenderer (stb_truetype + 8x8 fallback font),    |
|  EigenHelpers (Eigen 3.4, DontAlign CBs), MessageQueue/ReturnQueue           |
+-----------------------------------+------------------------------------------+
                                    |  Opaque Handles (GpuTypes.h)
+-----------------------------------v------------------------------------------+
|           Thin RHI Layer (src/c/D3dLib/Rhi/IGpuDevice.h)                     |
|  Windows: Dx11Device (.hlsl)       | macOS: MetalDevice (.metal, ARC)        |
|  Linux:   VulkanDevice (.glsl)     | Fallback: NullDevice                    |
+------------------------------------------------------------------------------+
```

## Layers & Responsibilities

### 1. Per-Viewer Engine State (`src/c/D3dLib/Global/ViewerContext.h`)
- **`ViewerContext`**: Non-copyable, non-movable owner of a viewer instance's `Renderer`, three cameras (`cameraDefaultMesh`, `cameraWidget`, `cameraText`), both thread-safe message queues, `std::atomic<bool> rendererInit`, playback/rotation/capture flags, per-frame `polygonRootNodes`, and an `onSetWindowSize` callback so resize commands never touch native window handles from `D3dLib`.
- **`initRenderResources()` / `shutdownRenderResources()`**: Create and tear down the renderer (optionally accepting an injected `IGpuDevice` for headless testing, or a `nullptr` window handle for offscreen rendering), cameras, and polygon roots cleanly.
- **`addErrorMessage()` / `addHrErrorMessage()`**: Route formatted errors (with `std::to_string(line)`) into that viewer's `ReturnQueue`. Platform error-code formatting (`<comdef.h>`) is confined to `#ifdef _WIN32` in `ViewerContext.cpp`.

### 2. Core Rendering Engine (`src/c/D3dLib`)
- **Portable C++20 Core**: Non-GPU code uses only standard C++20 (`std::chrono::steady_clock` in `Timer.h`, `std::filesystem::last_write_time` for shader hot-reload, `std::mutex`/`std::condition_variable` + wake callback in `MessageQueue`, non-blocking stderr + error-queue reporting instead of `MessageBoxA`, and `snprintf` instead of `sprintf`). `D3dLib` is built with `POSITION_INDEPENDENT_CODE ON` so it links cleanly into shared extensions (`_direct5d`).
- **Portable Math (`D3d/EigenHelpers.h`)**: All CPU transforms (`Camera`, `SceneNode`, `MeshPrimitive`, `Material`, `MaterialParams`, `Renderer`, `WindowContext`) use pure cross-platform **Eigen 3.4** with column vectors (`p' = M * p`) and `[0, 1]` clip-space Z—zero `DirectXMath` dependency. Matrices are uploaded `.transpose()` into constant buffers so row-vector `mul(Pos, World)` / `Pos * World` produces identical results across HLSL, MSL, and GLSL. `VertexShaderConstBuffer` uses `Eigen::DontAlign` with explicit `offsetof`/`sizeof` assertions so it remains exactly **208 bytes** regardless of AVX/AVX-512 alignment. Material parameter storage uses `Eigen::aligned_allocator`.
- **Thin RHI (`Rhi/GpuTypes.h`, `Rhi/IGpuDevice.h`)**: Isolates **all** graphics API headers behind `IGpuDevice`, exposing `backendName()`, `shaderExtension()`, and strongly-typed opaque `GpuHandle<Tag>` values (`GpuBufferHandle`, `GpuTextureHandle`, `GpuSamplerHandle`, etc.). `GpuTextureFormat` supports `R8Unorm`, `R16Unorm`, `R32Float`, `RGBA8Unorm`, `BGRA8Unorm`, and `D24UnormS8Uint`.
  - **`Dx11Device` (`Rhi/Dx11Device.h/.cpp`)**: Direct3D 11 + DXGI + `d3dcompiler` backend for Windows (`.hlsl`), with offscreen fallback when `nativeWindowHandle == nullptr`.
  - **`MetalDevice` (`Rhi/MetalDevice.h/.mm`, `-fobjc-arc`)**: Native Metal backend for macOS (`.metal`), supporting both `CAMetalLayer` presentation and offscreen readback targets.
  - **`VulkanDevice` (`Rhi/VulkanDevice.h/.cpp`)**: Native Vulkan 1.1 backend for Linux (`.glsl`), compiling GLSL 450 to SPIR-V at runtime via `shaderc` (preferring `shaderc_shared` over Ubuntu's incomplete `shaderc_combined` archive). Selects discrete GPU → integrated GPU → software rasterizer (Mesa `lavapipe`), flips viewport height negatively (core in Vulkan 1.1) to match DX11/Metal orientation, discards clip planes in fragment shaders (no optional `shaderClipDistance` requirement), and supports opt-in Khronos validation via `DIRECT5D_VULKAN_VALIDATION`. Currently offscreen-only (`nativeWindowHandle == nullptr`).
  - **`NullDevice` (`Rhi/NullDevice.h/.cpp`)**: Safe no-op backend used on Linux/Unix when Vulkan or `shaderc` development files are not found at configure time.
- **`Renderer` (`D3d/Renderer.cpp`)**: Holds a non-owning `ViewerContext*` and owns an `IGpuDevice` (declared first so it is destroyed last, after all GPU handles are released), swap chain/readback/depth targets, capture counter, and shader registries. Tracks currently bound vertex/pixel shaders per renderer instance and compiles `Shaders/<name><shaderExtension()>` with live file-timestamp hot-reloading and automatic fallback shaders.
- **`RenderTarget` (`D3d/RenderTarget.cpp`)**: Provides `SwapChainTarget` for on-screen presentation and `ReadbackRenderTarget` (`IGpuDevice::readbackRenderTarget` + `stb_image_write` PNG output) for GDI-free offscreen capture.
- **`SceneNode` & `RootSceneNode` (`D3d/SceneNode.cpp`)**: Organizes renderables into `Pre` (bounding border), `Main` (per-frame polygons and volume buffers), and `Post` (orientation widget) sections, supporting hierarchical transforms and ray-cast picking.
- **`VolumeInfo` (`D3d/VolumeInfo.cpp`)**: Stores 5D volume dimensions, physical voxel sizes, channel/frame counts, shared transfer-function parameters, and the image-to-model coordinate transform.
- **`MeshPrimitive` & `Material` (`D3d/MeshPrimitive.cpp`, `D3d/Material.cpp`)**: Encapsulates interleaved vertex/index GPU buffers (`VertexLayout` → `GpuVertexAttribute`), Möller–Trumbore ray-triangle picking, view-aligned volume slice quads (`ViewAlignedPlanes`), polygon materials, and 3D texture bindings (`Const3DTexture`).
- **`TextRenderer` & `TextAtlasTexture` (`D3d/TextRenderer.cpp`, `D3d/Texture.cpp`)**: Bakes font glyphs on the CPU using `stb_truetype` into a single-channel 2D atlas texture, with a **built-in 8×8 ASCII fallback font** when no system font file is available (e.g., minimal Linux containers).
- **Shaders (`src/c/D3dLib/Shaders/`)**: Five matching shaders in each language (`.hlsl`, `.metal`, `.glsl`), also synced to `src/matlab/+D3d/@Viewer/Shaders/` by `D3dMexLib`'s Windows post-build step:
  - `ViewAlignedVS` & `ViewAlignedVolumePS`: Multi-channel view-aligned volume compositing with per-channel quadratic transfer functions, optional gradient lighting (with zero-gradient `NaN` protection), depth attenuation, and front/back clip planes (`$NUM_CHAN` substituted before compile).
  - `StaticColorShader`: Lit/unlit 3D polygon and border rendering.
  - `TextShader`: Batched text and HUD rectangle overlay shader.
  - `Fallback`: Safe fallback shaders (all 9 vertex input layouts) used if a live shader edit fails to compile.
  - Single-file `.glsl` shaders select stages/entrypoints with `VERTEX_SHADER`, `FRAGMENT_SHADER`, and `ENTRY_<entryPoint>` macros.

### 3. Thread-Safe Messaging (`src/c/D3dLib/Messages`)
- **`MessageQueue` (`msgQueueToDirectX`)**: Pure C++20 queue protected by `std::mutex` and `std::condition_variable`, tracking in-flight message execution so synchronous callers (`forceWait = true`) block cleanly without polling and `clear()` never double-frees active messages. Dispatches each command via `Message::process(ViewerContext&)` and notifies the host loop through an optional wake callback (`setWakeCallback()`), invoked outside the mutex lock.
- **`ReturnQueue` (`msgQueueToMex`)**: Pure C++20 mutex-protected outbound queue carrying user interaction events (cell clicks, key presses, frame changes, errors, captured frame buffers) back to the host.

### 4. Platform Windowing (`src/c/D3dWindow`)
- Decoupled from `D3dLib` so alternative hosts (offscreen Python, WinUI `SwapChainPanel`, or future Linux X11/Wayland windows) can run without it.
- **Win32 (`WindowContext.h`, `MessageProcessor.cpp`)**: Stores `WindowContext` in `GWLP_USERDATA` during `WM_NCCREATE` (zero globals or mutable `static` locals). Runs the dedicated render thread (`messageLoop`), registering a `shared_ptr`-backed auto-reset wake event via `setWakeCallback()` (cleared by an RAII guard on exit), and sleeps via `MsgWaitForMultipleObjects` when idle.
- **macOS (`MacWindow.h/.mm`)**: Minimal Cocoa `NSWindow` + `CAMetalLayer` host supporting `StandaloneApp` on macOS.

### 5. Host Frontends (`src/c/Mex`, `src/matlab/+D3d`, `src/c/Python`, `src/c/Standalone`)
- **MATLAB MEX (`src/c/Mex`)**: Isolates the single static `MexSession` (`getMexSession()`) required by MATLAB's stateless `mexFunction` C ABI. Exposes ~45 commands via the `MexCommand` registry (`CommandList.h`) and owns `ModuleInfo` for DLL discovery.
- **MATLAB Package (`src/matlab/+D3d`)**: Wraps `D3d.Viewer` commands with helpers (`D3d.Open`, `D3d.LoadImage`, `D3d.Close`), transfer-function JSON serialization, interactive UI sliders, polygon mesh generation, and movie export utilities.
- **Python (`src/c/Python/PyDirect5D.cpp`, `src/python/direct5d/__init__.py`)**: `nanobind` bindings packaged with `scikit-build-core` (`pyproject.toml`). Creates a `ViewerContext` with a `nullptr` window handle and processes every command synchronously on the calling thread through the exact same `Message` classes used by MATLAB and `StandaloneApp`. Transposes C-order `(T, C, Z, Y, X)` uploads into MATLAB's y-fastest layout unless `column_major=True`.
- **Standalone (`src/c/Standalone`)**: Native entry point (Windows & macOS) that allocates a local `ViewerContext` and platform window, queues a synthetic multi-channel 3D volume, and launches the render loop.

### 6. Testing & CI (`tests/`, `scripts/benchmark.py`, `.github/workflows/ci.yml`)
- **`D3dLibTests`**: Headless C++20 suite covering `Vec`, `EigenHelpers`, `MessageQueue`, `ReturnQueue`, `Camera`, `MeshPrimitive`, `VertexLayout`, `ViewerContext`, `Rhi` (`MockGpuDevice` handle-leak checks), and `RenderSmokeTests` (real-GPU offscreen render and pixel assertions).
- **CI Matrix**: GitHub Actions (`actions/checkout@v7`, `actions/setup-python@v7`) builds and runs `ctest` plus a real-pixel `scripts/benchmark.py` smoke test on `windows-latest` (`DirectX 11`), `macos-latest` (`Metal`), and `ubuntu-latest` (`Vulkan` on Mesa `lavapipe`).

## Data Flow

1. **Initialize**: Host creates a `ViewerContext` (plus an optional `WindowContext`/`MacWindow`, or `nullptr` for offscreen) and initializes `Renderer` with the platform's `IGpuDevice`.
2. **Volume Setup**: `MessageInitVolume` creates `VolumeInfo`, sets physical scaling and frame slots, and builds the bounding border and view-aligned slice mesh.
3. **Texture Upload**: `MessageLoadTexture` or `MessageLoadTextureFrame` uploads 3D channel textures (`R8Unorm`) and attaches them to the per-frame scene graph.
4. **Render Pass**: Each dirty frame executes `Pre` (border) → `Main` (polygons, then volume slices with clip planes) → `Post` (orientation widget) → `TextOverlays` (labels, scale bar, frame number, optional FPS/timing stats) → `Present` / `Readback`.
5. **Feedback**: Interactive hosts enqueue clicks, hotkeys, and time changes into that viewer's `ReturnQueue` for polling (`D3d.Viewer.Poll`); offscreen Python callers drain errors directly and raise `RuntimeError`.
