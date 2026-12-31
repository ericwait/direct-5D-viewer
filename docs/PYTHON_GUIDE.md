# Python Usage & Hardware Benchmark Guide

The `direct5d` package wraps the **Direct 5D Viewer** C++20 rendering core using [`nanobind`](https://github.com/wjakob/nanobind). It provides an **offscreen** volume viewer that runs synchronously on the calling thread—no window, no event loop, and no MATLAB required—on every supported GPU backend:

| Platform | GPU Backend | Shader Format |
| :--- | :--- | :--- |
| Windows 10/11 | `DirectX 11` (`Dx11Device`) | `.hlsl` |
| macOS (Apple Silicon & Intel) | `Metal` (`MetalDevice`) | `.metal` |
| Linux (discrete/integrated GPU or Mesa `lavapipe`) | `Vulkan` (`VulkanDevice`) | `.glsl` (compiled to SPIR-V at runtime via `shaderc`) |
| Linux/Unix without Vulkan + `shaderc` dev packages | `Null` (`NullDevice`) | — (stays closed cleanly) |

**NumPy is optional.** All upload and capture operations have plain `bytes` equivalents (`load_volume_bytes()`, `capture_bytes()`, `save_png()`).

---

## Installation

### Option 1: Install the Python Package (`pip`)

Builds the wheel with `scikit-build-core`, CMake, and `nanobind` (`v2.5.0` fetched automatically during configure; `Eigen3` 3.4 is also fetched automatically if not installed):

```bash
pip install .
```

To build a reusable wheel:

```bash
pip wheel .
```

**System prerequisites:**
- **All platforms:** Python 3.9+, CMake 3.22+, C++20 compiler, Git (for fetching `nanobind`), and optionally NumPy.
- **Windows:** Visual Studio 2022 (or newer MSVC) with Windows SDK.
- **macOS:** Xcode Command Line Tools (`Metal`, `QuartzCore`, `Foundation`, `CoreGraphics` frameworks).
- **Linux (Ubuntu/Debian):** `libvulkan-dev libshaderc-dev mesa-vulkan-drivers vulkan-tools` (for `VulkanDevice` and software `lavapipe` fallback when no hardware GPU is present). Without `libvulkan-dev` and `libshaderc-dev`, `direct5d` still builds using `NullDevice`.

### Option 2: Build with CMake (`-DBUILD_PYTHON=ON`)

Useful for C++ development and running `scripts/benchmark.py` directly against a build tree without pip-installing:

```bash
cmake -S . -B build -DBUILD_TESTING=ON -DBUILD_PYTHON=ON
cmake --build build --config Release --target D3dLib D3dLibTests _direct5d --parallel
```

On Windows/macOS you can also add `StandaloneApp` to `--target`. Pass `-DPython_EXECUTABLE=/path/to/python` if multiple Python interpreters are installed.

---

## Quick Start

### With NumPy

```python
import numpy as np
import direct5d

print("Backend:", direct5d.default_backend_name())

# (C, Z, Y, X) uint8 C-contiguous array (x varies fastest)
volume = np.zeros((2, 128, 256, 256), dtype=np.uint8)
volume[0, 40:88, 96:160, 96:160] = 220
volume[1, 56:72, 64:192, 112:144] = 200

with direct5d.Viewer(1280, 720) as viewer:
    if not viewer.is_open:
        raise RuntimeError(f"No GPU backend available (got {viewer.backend_name!r})")

    viewer.init_volume(
        dims=(256, 256, 128),          # (x, y, z) voxel counts
        phys_size=(0.25, 0.25, 1.0),   # (px, py, pz) physical size per voxel
        num_channels=2,
        num_frames=1,
    )
    viewer.load_volume(volume)

    viewer.set_transfer_function(0, color=(0.1, 1.0, 0.25))
    viewer.set_transfer_function(1, color=(1.0, 0.15, 0.85))
    viewer.set_lighting(True)
    viewer.rotate_world(-0.4, 0.5, 0.0)

    rgba = viewer.capture()            # (720, 1280, 4) uint8 RGBA, alpha=255
    viewer.save_png("frame.png")
```

### Without NumPy (`bytes`)

```python
import direct5d

dims = (64, 64, 32)
num_channels = 2
raw = bytearray(num_channels * dims[2] * dims[1] * dims[0])

with direct5d.Viewer(640, 480) as viewer:
    if viewer.is_open:
        viewer.init_volume(dims, num_channels=num_channels)
        viewer.load_volume_bytes(raw)
        viewer.set_transfer_function(0, color=(0.0, 1.0, 0.0))
        viewer.set_transfer_function(1, color=(1.0, 0.0, 1.0))

        rgba_bytes = viewer.capture_bytes()  # 640 * 480 * 4 bytes, top row first
        viewer.save_png("frame.png")
```

---

## Memory Layout & Coordinates

### `dims` and `phys_size`
- `dims = (x, y, z)` are voxel counts along width, height, and depth.
- `phys_size = (px, py, pz)` is the physical size of **one voxel** along x, y, and z (default `(1.0, 1.0, 1.0)` = isotropic). Only the relative proportions affect the rendered image; total volume extent is `dims * phys_size`.

### Axis Order & `column_major`
- **`column_major=False` (default):** Expects C-contiguous `uint8` arrays shaped `(T, C, Z, Y, X)`, `(C, Z, Y, X)`, or `(Z, Y, X)` (`x` varies fastest), or a flat buffer of `T*C*Z*Y*X` bytes. Leading axes of length `1` may be omitted. Each slice is transposed on upload into the renderer's native y-fastest layout (one temporary buffer copy).
- **`column_major=True`:** Expects the renderer's native MATLAB-style layout where **`y` varies fastest**—C-order `(T, C, Z, X, Y)` / `(C, Z, X, Y)` / `(Z, X, Y)`, or Fortran-order `(Y, X, Z, C, T)`. Uploaded directly with **zero transpose copy**. `dims` and `phys_size` remain `(x, y, z)` either way.

### Rotation & Camera Convention
- Right-handed world coordinates with the volume centered at the origin and its longest side spanning `[-1, 1]`.
- The default camera sits at `(0, 0, -3)` looking at `(0, 0, 0)` with up `(0, 1, 0)`.
- `set_world_rotation(matrix)` accepts a `4×4` or `3×3` matrix (nested or flat row-major) using column-vector multiplication (`p' = M @ p`).
- `rotate_world(rx, ry, rz)` rotates about fixed view axes in radians: `new = Rz(rz) @ Ry(ry) @ Rx(rx) @ current`.

---

## API Reference (`direct5d.Viewer`)

### Module Functions
- `direct5d.default_backend_name() -> str` — Returns `'DirectX 11'`, `'Metal'`, `'Vulkan'`, or `'Null'` without touching the GPU.
- `direct5d.shader_dir() -> str` — Returns the path to the bundled `Shaders` directory.

### Constructor & Lifecycle
- `Viewer(width=1280, height=720, shader_dir="", dpi_scale=100)` — Creates an offscreen viewer. When `shader_dir` is empty, automatically locates the bundled `Shaders/` folder. Supports `with` context manager.
- `close()` — Releases the renderer and all GPU resources (safe to call repeatedly).
- Properties: `backend_name`, `is_open`, `num_frames`, `viewport_size`, `capture_size`, `dpi_scale`.

### Volume & Appearance
- `init_volume(dims, phys_size=(1.0, 1.0, 1.0), num_channels=1, num_frames=1, column_major=False)`
- `load_volume(data, buffer="original")` — Upload all frames and channels (`buffer`: `'original'` or `'processed'`).
- `load_volume_bytes(data, buffer="original")` — Same as `load_volume()` for flat `bytes`/`bytearray`/`memoryview`.
- `load_frame(data, frame=0, buffer="original")` — Upload all channels of one zero-based time frame.
- `set_transfer_function(channel, a=0.0, b=1.0, c=0.0, min_val=0.0, max_val=1.0, color=(1.0, 1.0, 1.0), alpha=1.0, buffer="original")` — Quadratic curve `a*x² + b*x + c` after clamping `x ∈ [0, 1]` to `[min_val, max_val]`.
- `set_frame(frame)` — Display a zero-based time frame.
- `set_lighting(on, buffer="original")` — Toggle gradient-based volume lighting.
- `set_attenuation(on, buffer="original")` — Toggle depth attenuation.

### Camera, Clipping & Viewport
- `set_camera(eye, look, up)` / `reset_view()`
- `set_world_rotation(matrix)` / `get_world_rotation()` / `rotate_world(rx=0.0, ry=0.0, rz=0.0)`
- `set_clip_planes(front, back)` — Defaults are `(-1.75, 1.75)` along the view direction from volume center.
- `set_background_color(r, g, b)`
- `set_viewport_size(width, height)` / `set_dpi_scale(scale)` — `dpi_scale=200` renders half width and height (¼ pixels).

### Polygons & Overlays
- `add_polygon(index, frame, faces, verts, normals, color, label="")` — Zero-based triangle indices `faces` `(F, 3)`, voxel-space `verts` `(V, 3)`, and `normals` `(V, 3)`. Accepts NumPy arrays, nested sequences, or flat `3*N` lists. Polygons start in wireframe mode.
- `delete_all_polygons()`
- `set_polygon_wireframe(on)` — `True` for wireframe, `False` for solid filled surfaces.
- `set_polygon_lighting(on)`
- `show_labels(on)`, `show_scale_bar(on)`, `show_frame_number(on)`, `show_widget(on)`

### Rendering & Readback
- `render()` — Draws one frame and reads back internally (discarded) so timing measures finished GPU work rather than queue submission.
- `capture() -> np.ndarray` — Returns `(H, W, 4)` `uint8` RGBA array (top row first, alpha `255`). Raises `ImportError` if NumPy is absent.
- `capture_bytes() -> bytes` — Returns tightly packed `W * H * 4` RGBA bytes (no NumPy required).
- `save_png(path)` — Renders one frame and saves it as an RGBA PNG (`str` or `os.PathLike`).

---

## Hardware Benchmarking (`scripts/benchmark.py`)

`scripts/benchmark.py` generates a deterministic synthetic multi-channel fluorescence volume (blobs in even channels, filaments in odd channels), uploads it, warms up shaders/resources, and times a spinning camera orbit. Every measured frame calls `render()`, so timings include **finished GPU execution + readback**.

### Common Commands

```bash
# Installed via pip (default: 256x256x128, 2 channels, 1280x720, 60 frames)
python scripts/benchmark.py

# With gradient lighting and PNG snapshot
python scripts/benchmark.py --lighting --save-png bench_lit.png

# Larger volume & extra channels
python scripts/benchmark.py --dims 512 512 256 --channels 4 --frames 30

# Against a CMake build directory (without pip install)
python scripts/benchmark.py --build-dir build

# Linux Vulkan validation check (debug builds / SDK with validation layers)
DIRECT5D_VULKAN_VALIDATION=1 python scripts/benchmark.py --frames 5 --warmup 2
```

### All Flags

| Flag | Default | Description |
| :--- | :--- | :--- |
| `--dims X Y Z` | `256 256 128` | Volume size in voxels |
| `--channels C` | `2` | Number of 8-bit channels |
| `--size W H` | `1280 720` | Viewport size in pixels |
| `--frames N` | `60` | Number of timed spin frames (`3°` per frame) |
| `--warmup W` | `5` | Untimed warm-up frames before timing |
| `--lighting` | off | Enable gradient-based volume lighting |
| `--attenuation` | off | Enable depth attenuation |
| `--dpi-scale S` | `100` | Render scale percentage (`200` = half width/height) |
| `--save-png PATH` | — | Save the final frame as a PNG |
| `--build-dir PATH` | — | Directory or CMake build root containing `_direct5d` |

> **Tip:** Shader folders on case-sensitive filesystems (Linux) must be named exactly `Shaders`. When running via `pip install .`, `Shaders/` is bundled beside the extension automatically; when using `--build-dir`, `direct5d` falls back to `src/c/D3dLib/Shaders/`.

---

## Known Limitations

- **Text overlays** (frame number, scale bar, polygon labels) are currently clipped by a pre-existing `TextCamera` near-plane issue on DX11/Vulkan offscreen renders.
- **Linux windowing:** `VulkanDevice` currently supports offscreen targets only (`nativeWindowHandle == nullptr`); interactive native Linux windowing is not yet implemented.
- **8-bit input:** Python uploads currently take `uint8` volumes while the underlying RHI (`GpuTextureFormat`) already includes `R16Unorm` and `R32Float` for upcoming 16-bit/float32 support.
