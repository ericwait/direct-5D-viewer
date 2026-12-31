# Direct 5D Viewer

![Direct 5D Viewer](d3d.png)

## Overview

**Direct 5D Viewer** is a lightweight, real-time GPU visualization tool for inspecting multi-dimensional microscopy datasets up to 5 dimensions: **X, Y, Z** (spatial), **Channel** (color/fluorophore), and **Time** (frames), alongside interactive 3D polygon/segmentation meshes and labels.

Built around a portable **C++20 / Eigen 3.4** rendering library (`D3dLib`) with a thin cross-platform RHI (`IGpuDevice`), the viewer ships with native GPU backends on all three desktop platforms:
- **Windows:** DirectX 11 (`Dx11Device`, `.hlsl`) + Win32 window (`D3dWindow`) + MATLAB MEX (`+D3d`) + `StandaloneApp`
- **macOS:** Metal (`MetalDevice`, `.metal`) + Cocoa window (`MacWindow`) + `StandaloneApp`
- **Linux:** Vulkan 1.1 (`VulkanDevice`, `.glsl` via `shaderc`, with Mesa `lavapipe` software fallback for headless systems and `NullDevice` fallback when Vulkan/`shaderc` dev packages are absent)
- **Python (all 3 OSes):** Offscreen `nanobind` package (`direct5d`) + cross-platform GPU benchmark (`scripts/benchmark.py`)

## Key Features

- **5D Volumetric Rendering**: Interactive multi-channel 3D volume visualization with per-channel quadratic transfer functions, anisotropic physical voxel scaling, depth clipping planes, optional gradient lighting, and time-series playback.
- **3D Polygon & Label Overlays**: Render segmentation meshes (solid or wireframe), per-object labels, dynamic scale bars, orientation widgets, and ray-cast polygon picking.
- **Cross-Platform Native GPU Backends**: Isolated `IGpuDevice` RHI with native `Dx11Device`, `MetalDevice`, and `VulkanDevice` backends plus `NullDevice` fallback—verified on every push across Windows, macOS, and Linux in GitHub Actions CI.
- **Python Offscreen API & Benchmarking**: `direct5d` (`nanobind` / `scikit-build-core`) renders offscreen with or without NumPy, paired with `scripts/benchmark.py` for apples-to-apples performance measurement across GPUs and OSes.
- **Live Shader Hot-Reload**: Automatically detects shader changes on disk and recompiles live, with safe fallback shaders on compile error.
- **Zero-Global Multi-Viewer Core**: All engine and window state is encapsulated in `ViewerContext` and `WindowContext`, allowing multiple viewer instances to coexist in a single process.
- **GDI-Free Font & Capture Pipeline**: Uses `stb_truetype` (with a built-in 8×8 ASCII fallback font) for text atlas baking and `stb_image_write` for offscreen PNG capture.

## Repository Layout

| Directory | Description |
| :--- | :--- |
| `src/c/D3dLib/` | Portable C++20 engine core, scene graph, camera, Eigen 3.4 math, RHI (`Dx11Device`, `MetalDevice`, `VulkanDevice`, `NullDevice`), `.hlsl`/`.metal`/`.glsl` shaders, and thread-safe message queues |
| `src/c/D3dWindow/` | Platform windowing layer: Win32 (`WindowContext`, `MessageProcessor.cpp`) and macOS Cocoa (`MacWindow.h/.mm`) |
| `src/c/Mex/` | MATLAB MEX bridge (`D3dMexLib` -> `Mex.mexw64`) |
| `src/c/Python/` | Python `nanobind` extension module (`_direct5d`) |
| `src/c/Standalone/` | Minimal standalone native demo app (`StandaloneApp`, Windows & macOS) |
| `src/c/Thirdparty/` | Vendored single-header libraries (`stb_truetype.h`, `stb_image_write.h`) |
| `src/matlab/+D3d/` | High-level MATLAB API, transfer-function UI, polygon/movie helpers, and `@Viewer` class |
| `src/python/direct5d/` | Python package wrapper (`direct5d.Viewer`) |
| `scripts/` | Cross-platform hardware benchmark (`benchmark.py`) |
| `tests/` | Headless C++20 unit test suite (`D3dLibTests`, including real-GPU `RenderSmokeTests`) |
| `docs/` | [Architecture overview](docs/ARCHITECTURE.md), [MATLAB guide](docs/MATLAB_GUIDE.md), and [Python & benchmark guide](docs/PYTHON_GUIDE.md) |

## Getting Started

### Prerequisites

- **CMake 3.22+** and a **C++20 compiler** (Visual Studio 2022 on Windows, Xcode Command Line Tools on macOS, GCC/Clang on Linux)
- **Eigen 3.4+** *(optional — automatically fetched via CMake `FetchContent` if not found locally or via `vcpkg`)*
- **Python 3.9+** *(optional — required only for `-DBUILD_PYTHON=ON`, `pip install .`, and `scripts/benchmark.py`; NumPy is optional)*
- **Linux Vulkan deps** *(optional — `libvulkan-dev libshaderc-dev mesa-vulkan-drivers vulkan-tools`; without them CMake falls back cleanly to `NullDevice`)*
- **MATLAB** *(optional — Windows only, required to build `D3dMexLib` and use `+D3d`)*

### Building with CMake

Configure and build from the repository root:

```bash
cmake -S . -B build -DBUILD_TESTING=ON -DBUILD_PYTHON=ON
cmake --build build --config Release --parallel
```

- If `VCPKG_ROOT` is set on Windows, CMake automatically uses its toolchain file.
- If `Eigen3` 3.4 is not already installed, CMake fetches the header-only Eigen 3.4.0 archive automatically during configure.
- If MATLAB is installed on Windows, `D3dMexLib` is built and automatically copied to `src/matlab/+D3d/@Viewer/Mex.mexw64` along with the `Shaders/` folder.
- Run the standalone demo with `.\build\bin\Release\StandaloneApp.exe` (Windows) or `./build/bin/StandaloneApp` (macOS).

### Running Tests

```bash
ctest --test-dir build -C Release --output-on-failure
```

`D3dLibTests` runs unit tests plus `RenderSmokeTests`, which renders a real offscreen frame through the platform backend (`DirectX 11`, `Metal`, or `Vulkan`, skipping cleanly on `NullDevice`).

### Using from Python & Benchmarking

```bash
pip install .
python scripts/benchmark.py
```

Or run the benchmark directly against a CMake build tree:

```bash
python scripts/benchmark.py --build-dir build --lighting --save-png bench.png
```

See the [Python Usage & Benchmark Guide](docs/PYTHON_GUIDE.md) for installation details, NumPy/bytes examples, axis-order conventions, and API documentation.

### Using from MATLAB

Add `src/matlab` to your MATLAB path and open a 3D–5D volume:

```matlab
addpath('path/to/direct-5D-viewer/src/matlab');
im = randi([0 255], 128, 128, 50, 2, 10, 'uint8');
D3d.Open(im);
```

See the [MATLAB Usage Guide](docs/MATLAB_GUIDE.md) for metadata structs, transfer functions, scripting, and keyboard/mouse shortcuts, and [Architecture Documentation](docs/ARCHITECTURE.md) for internals.

## Continuous Integration

Every push and pull request runs `.github/workflows/ci.yml` across all three platforms (`windows-latest` DirectX 11, `macos-latest` Metal, `ubuntu-latest` Vulkan on Mesa `lavapipe`), building `D3dLib`, `D3dLibTests`, `_direct5d` (plus `StandaloneApp` on Windows/macOS), running `ctest`, and executing a real-pixel `scripts/benchmark.py` smoke test.

## Contributing

Contributions are welcome! Please read [CONTRIBUTING.md](CONTRIBUTING.md) and our [Code of Conduct](CODE_OF_CONDUCT.md) before opening a pull request.

## License

Distributed under the **BSD 3-Clause License**. See [LICENSE](LICENSE) for details.
