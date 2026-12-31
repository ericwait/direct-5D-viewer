# Direct 5D Viewer

![Direct 5D Viewer](d3d.png)

## Overview

**Direct 5D Viewer** is a lightweight, real-time GPU visualization tool for inspecting multi-dimensional microscopy datasets up to 5 dimensions: **X, Y, Z** (spatial), **Channel** (color/fluorophore), and **Time** (frames), alongside interactive 3D polygon/segmentation meshes and labels.

Built around a native **C++20 / DirectX 11** rendering library (`D3dLib`) decoupled from its Win32 windowing layer (`D3dWindow`), the viewer ships with both a **MATLAB MEX interface** (`+D3d`) and a **standalone Windows executable** (`StandaloneApp`).

## Key Features

- **5D Volumetric Rendering**: Interactive multi-channel 3D volume visualization with per-channel transfer functions, anisotropic physical voxel scaling, depth clipping planes, and time-series playback.
- **3D Polygon & Label Overlays**: Render segmentation meshes (solid or wireframe), per-object labels, dynamic scale bars, orientation widgets, and ray-cast polygon picking.
- **Live Shader Hot-Reload**: Automatically detects HLSL changes on disk and recompiles shaders live, with safe fallback shaders on compile error.
- **MATLAB & Standalone Frontends**: Control every aspect of the viewer programmatically from MATLAB via MEX commands or run `StandaloneApp` directly.
- **Zero-Global Multi-Viewer Core**: All engine and window state is encapsulated in `ViewerContext` and `WindowContext`, allowing multiple viewer instances to coexist in a single process.
- **Portable Core & Thin RHI**: Non-GPU engine code uses standard C++20 and Eigen 3.4; all DirectX 11 calls are isolated behind `IGpuDevice` (`src/c/D3dLib/Rhi/Dx11Device.*`), ready for future cross-platform backends (Metal, Vulkan, WebGPU).
- **GDI-Free Font & Capture Pipeline**: Uses `stb_truetype` for text atlas baking and `stb_image_write` for offscreen PNG capture over a `DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL` swap chain.

## Repository Layout

| Directory | Description |
| :--- | :--- |
| `src/c/D3dLib/` | Core DirectX 11 renderer, scene graph, camera, HLSL shaders, and thread-safe message queues |
| `src/c/D3dWindow/` | Win32 window creation, event-driven message loop, input handling, and window-specific messages |
| `src/c/Mex/` | MATLAB MEX bridge (`D3dMexLib` -> `Mex.mexw64`) |
| `src/c/Standalone/` | Minimal standalone Windows demo app (`StandaloneApp`) |
| `src/c/Thirdparty/` | Vendored single-header libraries (`stb_truetype.h`, `stb_image_write.h`) |
| `src/matlab/+D3d/` | High-level MATLAB API, transfer-function UI, polygon/movie helpers, and `@Viewer` class |
| `tests/` | Headless C++20 unit test suite (`D3dLibTests`) |
| `docs/` | [Architecture overview](docs/ARCHITECTURE.md) and [MATLAB usage guide](docs/MATLAB_GUIDE.md) |

## Getting Started

### Prerequisites

- **Windows 10/11** (64-bit, DirectX 11 capable GPU)
- **CMake 3.22+**
- **Visual Studio 2022** (or newer MSVC toolchain with C++20 support)
- **MATLAB** *(optional — required only to build the `D3dMexLib` MEX target and use `+D3d`)*
- **Eigen 3.4+** *(optional — automatically fetched via CMake `FetchContent` if not found locally or via `vcpkg`)*

### Building with CMake

Configure and build from the repository root:

```powershell
cmake -S . -B build
cmake --build build --config Release
```

- If `VCPKG_ROOT` is set in your environment, CMake automatically uses its toolchain file.
- If `Eigen3` 3.4 is not already installed, CMake fetches the header-only Eigen 3.4.0 archive automatically during configure.
- If MATLAB is installed, `D3dMexLib` is built and automatically copied to `src/matlab/+D3d/@Viewer/Mex.mexw64` along with the `Shaders/` folder. If MATLAB is not found, `D3dLib`, `StandaloneApp`, and `D3dLibTests` still build cleanly.

To run the standalone demo:

```powershell
.\build\bin\Release\StandaloneApp.exe
```

### Running Tests

```powershell
ctest --test-dir build -C Release --output-on-failure
```

### Using from MATLAB

Add `src/matlab` to your MATLAB path and open a 3D–5D volume:

```matlab
addpath('path/to/direct-5D-viewer/src/matlab');
im = randi([0 255], 128, 128, 50, 2, 10, 'uint8');
D3d.Open(im);
```

See the [MATLAB Usage Guide](docs/MATLAB_GUIDE.md) for metadata structs, transfer functions, scripting, and keyboard/mouse shortcuts, and [Architecture Documentation](docs/ARCHITECTURE.md) for internals.

## Contributing

Contributions are welcome! Please read [CONTRIBUTING.md](CONTRIBUTING.md) and our [Code of Conduct](CODE_OF_CONDUCT.md) before opening a pull request.

## License

Distributed under the **BSD 3-Clause License**. See [LICENSE](LICENSE) for details.
