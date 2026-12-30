# Contributing to Direct 5D Viewer

Thank you for your interest in contributing to **Direct 5D Viewer**!

## Ways to Contribute

### Reporting Bugs
- Use a clear, descriptive title and include steps to reproduce.
- Share your environment details: Windows version, GPU model/driver, CMake & MSVC versions, and MATLAB version (if applicable).
- Attach screenshots or minimal synthetic reproduction scripts when possible.

### Suggesting Enhancements
- Describe the use case (e.g., bioimaging workflow, rendering feature, or API ergonomics) and expected behavior.

## Development Workflow

### Prerequisites
- Windows 10/11 (x64), CMake 3.22+, Visual Studio 2022 (C++20)
- MATLAB *(optional, only needed when modifying `src/c/Mex` or `src/matlab`)*

### Build & Test Locally

```powershell
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

### Style Guidelines

#### C++ (`src/c/`)
- Target standard **C++20** with no compiler-specific extensions (`CMAKE_CXX_EXTENSIONS OFF`).
- Prefer RAII, smart pointers, and standard synchronization primitives (`std::mutex`, `std::condition_variable`, `std::atomic`) over raw Win32 handles and manual `new`/`delete`.
- Keep DirectX/Win32 platform code isolated inside `D3dLib/D3d` and `D3dWindow`.
- Ensure all COM objects and GPU resources are released cleanly on both normal teardown and error paths.
- Keep `src/c/D3dLib/Shaders/*.hlsl` and `src/matlab/+D3d/@Viewer/Shaders/*.hlsl` in sync.

#### MATLAB / MEX (`src/matlab/`, `src/c/Mex/`)
- Validate MEX inputs (`nrhs`, `prhs`, types, dimensions) rigorously in `check()` to avoid crashing MATLAB.
- Follow existing `+D3d` package naming (`PascalCase` for public package functions and class methods, `camelCase` for local variables).

## Pull Requests

1. Fork the repository and create your branch from `main`.
2. Add or update unit tests for new behavior or bug fixes.
3. Verify the CMake Release build and `ctest` pass with zero errors.
4. Open a pull request describing what changed and why.

## License

By contributing, you agree that your contributions will be licensed under the [BSD 3-Clause License](LICENSE).
