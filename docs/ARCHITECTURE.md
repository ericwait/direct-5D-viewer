# System Architecture

## Overview

**Direct 5D Viewer** renders multi-dimensional microscopy datasets across 5 dimensions—**X, Y, Z** (spatial), **Channel** (C), and **Time** (T)—combined with interactive 3D polygon overlays. It separates the core GPU renderer (`D3dLib`), the Win32 windowing layer (`D3dWindow`), and host frontends (`Mex` for MATLAB, `Standalone` for a native executable).

`D3dLib`, `D3dWindow`, and `StandaloneApp` hold **zero global or mutable static state**: every viewer instance is self-contained inside a `ViewerContext` paired with a `WindowContext`, so multiple viewers can coexist safely in a single process.

```text
+---------------------------+     +--------------------------+
|  MATLAB Frontend (+D3d)   |     |  StandaloneApp (WinMain) |
|  UI Controls & Scripting  |     |  Local ViewerContext +   |
+-------------+-------------+     |  WindowContext           |
              |                   +------------+-------------+
+-------------v-------------+                  |
|   MEX Bridge (src/c/Mex)  |                  |
|  MexSession (C ABI shim)  |                  |
|  45+ MexCommand handlers  |                  |
+-------------+-------------+                  |
              |  Per-Instance Thread-Safe Queues
              |  (ViewerContext::msgQueueToDirectX / msgQueueToMex)
+-------------v--------------------------------v-------------+
|              Win32 Window Layer (src/c/D3dWindow)          |
|  WindowContext (GWLP_USERDATA), event-driven messageLoop   |
+-----------------------------+------------------------------+
                              |
+-----------------------------v------------------------------+
|          Core Rendering Engine (src/c/D3dLib)              |
|  ViewerContext -> Renderer (DX11), RootSceneNode,          |
|  VolumeInfo, Camera, MeshPrimitive, Material,              |
|  TextRenderer (stb_truetype), ReadbackRenderTarget         |
|  (stb_image_write), HLSL Shaders                           |
+------------------------------------------------------------+
```

## Layers & Responsibilities

### 1. Per-Viewer Engine State (`src/c/D3dLib/Global/ViewerContext.h`)
- **`ViewerContext`**: Non-copyable, non-movable owner of a viewer instance's `Renderer`, three cameras (`cameraDefaultMesh`, `cameraWidget`, `cameraText`), both thread-safe message queues, `std::atomic<bool> rendererInit`, playback/rotation/capture flags, per-frame `polygonRootNodes`, and an `onSetWindowSize` callback so resize commands never touch `HWND` from `D3dLib`.
- **`initRenderResources()` / `shutdownRenderResources()`**: Create and tear down the renderer, cameras, and polygon roots cleanly.
- **`addErrorMessage()` / `addHrErrorMessage()`**: Route formatted errors (with `std::to_string(line)`) into that viewer's `ReturnQueue`.

### 2. Core Rendering Engine (`src/c/D3dLib`)
- **Portable Math (`D3d/EigenHelpers.h`)**: All CPU transforms (`Camera`, `SceneNode`, `MeshPrimitive`, `Material`, `MaterialParams`, `Renderer`, `WindowContext`) use pure cross-platform **Eigen 3.4** with column vectors (`p' = M * p`) and `[0, 1]` clip-space Z—zero `DirectXMath` dependency. Matrices are uploaded `.transpose()` into HLSL constant buffers (`mul(Pos, World)`). Material parameter storage uses `Eigen::aligned_allocator` for 16-byte SIMD alignment.
- **`Renderer` (`D3d/Renderer.cpp`)**: Holds a non-owning `ViewerContext*` and owns the DirectX 11 device, context, DXGI factory, swap chain (`DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL`), depth/rasterizer/blend states, capture counter, and shader registries. Tracks currently bound vertex/pixel shaders per renderer instance and compiles HLSL with live file-timestamp hot-reloading and automatic fallback shaders (`Fallback.hlsl`).
- **`RenderTarget` (`D3d/RenderTarget.cpp`)**: Provides `SwapChainTarget` for on-screen presentation and `ReadbackRenderTarget` (staging texture + `stb_image_write` PNG output) for GDI-free offscreen capture.
- **`SceneNode` & `RootSceneNode` (`D3d/SceneNode.cpp`)**: Organizes renderables into `Pre` (bounding border), `Main` (per-frame polygons and volume buffers), and `Post` (orientation widget) sections, supporting hierarchical transforms and ray-cast picking.
- **`VolumeInfo` (`D3d/VolumeInfo.cpp`)**: Stores 5D volume dimensions, physical voxel sizes, channel/frame counts, shared transfer-function parameters, and the image-to-model coordinate transform.
- **`MeshPrimitive` & `Material` (`D3d/MeshPrimitive.cpp`, `D3d/Material.cpp`)**: Encapsulates interleaved vertex/index GPU buffers (`VertexLayout`), Möller–Trumbore ray-triangle picking, view-aligned volume slice quads (`ViewAlignedPlanes`), polygon materials, and 3D texture bindings (`Const3DTexture`).
- **`TextRenderer` & `TextAtlasTexture` (`D3d/TextRenderer.cpp`, `D3d/Texture.cpp`)**: Bakes font glyphs on the CPU using `stb_truetype` into a single-channel 2D atlas texture and batches dynamic text/scale-bar quads without Win32 GDI.
- **Shaders (`Shaders/`)**:
  - `ViewAlignedVS.hlsl` & `ViewAlignedVolumePS.hlsl`: Multi-channel view-aligned volume compositing with per-channel quadratic transfer functions, optional gradient lighting (with zero-gradient `NaN` protection), depth attenuation, and front/back clip planes.
  - `StaticColorShader.hlsl`: Lit/unlit 3D polygon and border rendering.
  - `TextShader.hlsl`: Batched text and HUD rectangle overlay shader.
  - `Fallback.hlsl`: Safe fallback shaders used if a live shader edit fails to compile.

### 3. Thread-Safe Messaging (`src/c/D3dLib/Messages`)
- **`MessageQueue` (`msgQueueToDirectX`)**: Protected by `std::mutex` and `std::condition_variable`, tracking in-flight message execution so synchronous callers (`forceWait = true`) block cleanly without polling and `clear()` never double-frees active messages. Dispatches each command via `Message::process(ViewerContext&)` and signals a Win32 auto-reset wake event (`getWakeEvent()`) to wake the render thread immediately.
- **`ReturnQueue` (`msgQueueToMex`)**: Mutex-protected outbound queue carrying user interaction events (cell clicks, key presses, frame changes, errors, captured frame buffers) back to the host.

### 4. Win32 Windowing & Event Loop (`src/c/D3dWindow`)
- Decoupled from `D3dLib` so alternative windowing or UI hosts (such as WinUI `SwapChainPanel` or future cross-platform windows) can inject a surface handle directly into `ViewerContext::initRenderResources()`.
- **`WindowContext` (`WindowContext.h`)**: Holds per-window Win32 handles (`HINSTANCE`, `HWND`, `termEvent`), viewer pointer, viewport dimensions, input drag/modifier state, and animation/capture timers. Stored in `GWLP_USERDATA` during `WM_NCCREATE` so `wndProc` needs no globals or mutable `static` locals.
- **`MessageProcessor.cpp`**: Runs the dedicated render thread (`messageLoop(WindowContext*)`), draining Win32 input messages, processing queued engine commands, updating playback/rotation/shader hot-reload timers (`std::chrono::steady_clock`), and rendering when dirty. When idle, it sleeps via `MsgWaitForMultipleObjects` on `termEvent`, the queue wake event, and Win32 input events (`QS_ALLINPUT`) to keep idle CPU usage near zero.
- **`windowInit()` / `windowShutdown()`**: Pair window creation and `onSetWindowSize` wiring with clean teardown and class unregistration.

### 5. Host Frontends (`src/c/Mex`, `src/matlab/+D3d`, `src/c/Standalone`)
- **MATLAB MEX (`src/c/Mex`)**: Isolates the single static `MexSession` (`getMexSession()`) required by MATLAB's stateless `mexFunction` C ABI. Exposes ~45 commands via the `MexCommand` registry (`CommandList.h`) and owns `ModuleInfo` for DLL discovery.
- **MATLAB Package (`src/matlab/+D3d`)**: Wraps `D3d.Viewer` commands with user-friendly helpers (`D3d.Open`, `D3d.LoadImage`, `D3d.Close`), transfer-function JSON serialization, interactive UI sliders, polygon mesh generation, and movie export utilities.
- **Standalone (`src/c/Standalone`)**: Minimal Win32 entry point that allocates a local `ViewerContext` and `WindowContext` in `WinMain`, queues a synthetic multi-channel 3D volume, and launches `messageLoop`.

## Data Flow

1. **Initialize**: Host creates a `ViewerContext` and `WindowContext`, starts the render thread, creates the window (`D3dWindow`), and initializes the DirectX 11 `Renderer` (`D3dLib`).
2. **Volume Setup**: `MessageInitVolume` creates `VolumeInfo`, sets physical scaling and frame slots, and builds the bounding border and view-aligned slice mesh.
3. **Texture Upload**: `MessageLoadTexture` or `MessageLoadTextureFrame` uploads 3D channel textures (`DXGI_FORMAT_R8_UNORM`) and attaches them to the per-frame scene graph.
4. **Render Pass**: Each dirty frame executes `Pre` (border) -> `Main` (polygons, then volume slices with clip planes) -> `Post` (orientation widget) -> `TextOverlays` (labels, scale bar, frame number, optional FPS/timing stats) -> `Present`.
5. **Feedback**: User clicks, hotkeys, and time changes enqueue events into that viewer's `ReturnQueue` for host polling (`D3d.Viewer.Poll`).
