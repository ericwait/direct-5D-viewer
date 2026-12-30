# MATLAB Usage Guide for Direct 5D Viewer

This guide covers how to launch, control, and script Direct 5D Viewer from MATLAB using the `+D3d` package.

## 1. Setup

Add `src/matlab` to your MATLAB path:

```matlab
addpath('path/to/direct-5D-viewer/src/matlab');
```

> **Note on optional add-ons:**
> - Passing a raw MATLAB array (`D3d.Open(im)`) with explicit `imData` works standalone for `uint8` images.
> - Loading microscope metadata files from disk (`D3d.Open([], [], path)`), automatic type conversion/normalization for non-`uint8` images, and helper utilities use the **Microscope Utilities** toolbox (`MicroscopeData`, `ImUtils`, `Utils`).
> - Movie encoding helpers in `+D3d/+Movie` use the **FFmpeg Toolbox**.

## 2. Opening the Viewer

### Basic Usage (Image Array Only)

Provide a 3D, 4D, or 5D `uint8` array ordered `(Y, X, Z, Channel, Time)`:

```matlab
% Create a 5D random noise volume: (Y, X, Z, Channel, Time)
im = randi([0 255], 128, 128, 50, 2, 10, 'uint8');

% Open the viewer
D3d.Open(im);
```

### With Physical Metadata

Provide an `imData` struct for accurate anisotropic voxel scaling and dataset naming:

```matlab
imData.Dimensions = [256, 256, 50];         % [X, Y, Z]
imData.NumberOfChannels = 2;
imData.NumberOfFrames = 10;
imData.PixelPhysicalSize = [0.5, 0.5, 1.0]; % [X, Y, Z] in microns
imData.DatasetName = 'MySample';
imData.imageDir = '.';

D3d.Open(im, imData);
```

## 3. Programmatic Control

### Updating Volumes or Individual Frames

```matlab
newFrame = randi([0 255], 128, 128, 50, 2, 'uint8');

% Load into buffer 1 ('original') or buffer 2 ('processed') at frame 5
D3d.LoadImage(newFrame, 1, 5);
D3d.Update();
```

### Checking Status & Closing

```matlab
if D3d.IsOpen()
    D3d.Update();
end

% Cleanly close the window, render thread, and MATLAB polling timer
D3d.Close();
```

### Transfer Functions

Save and reload channel color/opacity transfer functions as JSON:

```matlab
D3d.SaveTransferFunction('MySettings.json');
D3d.LoadTransferFunction('MySettings.json');
```

## 4. Interactive Controls (Viewer Window)

| Input | Action |
| :--- | :--- |
| **Left-drag** | Rotate volume (`Shift` locks Y-axis, `Ctrl` locks X-axis, `Alt` fine control) |
| **Mouse wheel** | Zoom camera (`Ctrl` adjusts front clip plane, `Shift` adjusts back clip plane, `Ctrl+Shift` adjusts near plane) |
| **Right-click** | Pick polygon / send click event to MATLAB (`Ctrl+Right-click` sends `cellSelected`) |
| **Arrow keys** | Pan camera |
| **Page Up / Page Down** | Previous / next time frame (`Home` / `End` jump to first / last frame) |
| **`Space`** | Toggle time playback |
| **`S`** | Toggle continuous 360° spin |
| **`R`** / **`C`** | Reset world rotation / reset camera & clip planes |
| **`H`** / **`L`** / **`W`** | Toggle polygons / labels / orientation widget |
| **`B`** / **`Ctrl+B`** | Toggle scale bar / scale text |
| **`F`** / **`Ctrl+F`** / **`Ctrl+Alt+F`** | Toggle frame number / FPS / detailed render timing stats |
| **`Ctrl+P`** | Capture current view to PNG |
| **`Ctrl+Shift+1..4`** / **`Ctrl+Alt+1..4`** | Resize viewport to 1080p / 4K single- or multi-panel movie presets |

## 5. Key API Entry Points

- `D3d.Open(im, imData, imagePath, mesagePkgStr)` — Initialize viewer, load data, and start polling timer.
- `D3d.LoadImage(im, bufferNum, frameNumber, normalize, prctSat)` — Upload 3D–5D data to buffer `1` (original) or `2` (processed).
- `D3d.Update()` — Force a render pass.
- `D3d.IsOpen()` — Check whether the viewer window is active.
- `D3d.Close()` — Shut down viewer and timers.
- `D3d.Viewer.*` — Low-level MEX wrappers (e.g., `SetFrame`, `SetWindowSize`, `AddPolygons`, `CaptureWindow`, `TransferFunction`).
