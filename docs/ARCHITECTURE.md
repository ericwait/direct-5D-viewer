# System Architecture

## Overview

**Direct 5D Viewer** renders multi-dimensional microscopy datasets across 5 dimensions—**X, Y, Z** (spatial), **Channel** (C), and **Time** (T)—combined with interactive 3D polygon overlays. It separates the core GPU renderer (`D3dLib`), the Win32 windowing layer (`D3dWindow`), and host frontends (`Mex` for MATLAB, `Standalone` for a native executable).

```text
+---------------------------+     +--------------------------+
|  MATLAB Frontend (+D3d)   |     |  StandaloneApp (WinMain) |
|  UI Controls & Scripting  |     +------------+-------------+
+-------------+-------------+                  |
              |                                |
+-------------v-------------+                  |
|   MEX Bridge (src/c/Mex)  |                  |
|  45+ MexCommand handlers  |                  |
+-------------+-------------+                  |
              |  Thread-Safe Command & Return Queues
              |  (MessageQueue / ReturnQueue: std::mutex + cv + wakeEvent)
+-------------v--------------------------------v-------------+
|              Win32 Window Layer (src/c/D3dWindow)          |
|  Window creation, input handling, event-driven messageLoop |
+-----------------------------+------------------------------+
                              |
+-----------------------------v------------------------------+
|          Core Rendering Engine (src/c/D3dLib)              |
|  Renderer (DX11), RootSceneNode, VolumeInfo, Camera,       |
|  MeshPrimitive, Material, TextRenderer (stb_truetype),     |
|  ReadbackRenderTarget (stb_image_write), HLSL Shaders      |
+------------------------------------------------------------+
```

## Layers & Responsibilities

### 1. Core Rendering Engine (`src/c/D3dLib`)
- **`Renderer` (`D3d/Renderer.cpp`)**: Owns the DirectX 11 device, context, DXGI factory, swap chain (`DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL`), depth/rasterizer/blend states, and shader registries. Tracks currently bound vertex/pixel shaders per renderer instance and compiles HLSL with live file-timestamp hot-reloading and automatic fallback shaders (`Fallback.hlsl`).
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

### 2. Thread-Safe Messaging (`src/c/D3dLib/Messages`)
- **`MessageQueue` (`gMsgQueueToDirectX`)**: Protected by `std::mutex` and `std::condition_variable`, tracking in-flight message execution so synchronous callers (`forceWait = true`) block cleanly without polling and `clear()` never double-frees active messages. Also signals a Win32 auto-reset wake event (`getWakeEvent()`) to wake the render thread immediately.
- **`ReturnQueue` (`gMsgQueueToMex`)**: Mutex-protected outbound queue carrying user interaction events (cell clicks, key presses, frame changes, errors, captured frame buffers) back to the host.

### 3. Win32 Windowing & Event Loop (`src/c/D3dWindow`)
- Decoupled from `D3dLib` so alternative windowing or UI hosts (such as WinUI `SwapChainPanel` or future cross-platform windows) can inject a surface handle directly into `Renderer::init()`.
- **`MessageProcessor.cpp`**: Runs the dedicated render thread (`messageLoop`), draining Win32 input messages, processing queued engine commands, updating playback/rotation/shader hot-reload timers (`std::chrono::steady_clock`), and rendering when dirty. When idle, it sleeps via `MsgWaitForMultipleObjects` on `gTermEvent`, the queue wake event, and Win32 input events (`QS_ALLINPUT`) to keep idle CPU usage near zero.

### 4. Host Frontends (`src/c/Mex`, `src/matlab/+D3d`, `src/c/Standalone`)
- **MATLAB MEX (`src/c/Mex`)**: Exposes ~45 commands via the `MexCommand` registry (`CommandList.h`), marshaling MATLAB arrays into `MessageQueue` commands on the background render thread.
- **MATLAB Package (`src/matlab/+D3d`)**: Wraps `D3d.Viewer` commands with user-friendly helpers (`D3d.Open`, `D3d.LoadImage`, `D3d.Close`), transfer-function JSON serialization, interactive UI sliders, polygon mesh generation, and movie export utilities.
- **Standalone (`src/c/Standalone`)**: Minimal Win32 entry point that queues a synthetic multi-channel 3D volume and launches `messageLoop` directly without MATLAB.

## Data Flow

1. **Initialize**: Host starts the render thread, creating the window (`D3dWindow`) and DirectX 11 `Renderer` (`D3dLib`).
2. **Volume Setup**: `MessageInitVolume` creates `VolumeInfo`, sets physical scaling and frame slots, and builds the bounding border and view-aligned slice mesh.
3. **Texture Upload**: `MessageLoadTexture` or `MessageLoadTextureFrame` uploads 3D channel textures (`DXGI_FORMAT_R8_UNORM`) and attaches them to the per-frame scene graph.
4. **Render Pass**: Each dirty frame executes `Pre` (border) -> `Main` (polygons, then volume slices with clip planes) -> `Post` (orientation widget) -> `TextOverlays` (labels, scale bar, frame number, optional FPS/timing stats) -> `Present`.
5. **Feedback**: User clicks, hotkeys, and time changes enqueue events into `ReturnQueue` for host polling (`D3d.Viewer.Poll`).
