#!/usr/bin/env python3
# Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
# All rights reserved.
#
# Redistribution and use in source and binary forms, with or without
# modification, are permitted under the terms of the BSD 3-Clause License.
# See the LICENSE file in the project root for full license text.

"""Hardware benchmark for the direct5d offscreen volume renderer.

Builds a deterministic, fluorescence-like synthetic volume (blobs in the even
channels, filaments in the odd ones), uploads it, then times a spin: the scene
is rotated a little and rendered, frame after frame. Every timed frame is read
back from the GPU, so the times cover finished GPU work and not just the
submission of draw calls.

    python scripts/benchmark.py
    python scripts/benchmark.py --dims 512 512 256 --lighting --save-png spin.png
    python scripts/benchmark.py --build-dir build/src/c/Python/Release

Runs with or without NumPy. On a platform that has no GPU backend yet (the
"Null" backend) it reports that and exits successfully.
"""

import argparse
import math
import os
import platform
import statistics
import subprocess
import sys
import time

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# Degrees the scene turns between two timed frames
SPIN_STEP_DEGREES = 3.0

CHANNEL_COLORS = [
    (0.10, 1.00, 0.25),
    (1.00, 0.15, 0.85),
    (0.20, 0.55, 1.00),
    (1.00, 0.80, 0.10),
    (0.10, 0.95, 0.95),
    (1.00, 0.35, 0.10),
]


def parse_args(argv=None):
    parser = argparse.ArgumentParser(
        description="Benchmark the direct5d offscreen volume renderer on this machine's GPU.")
    parser.add_argument("--dims", nargs=3, type=int, default=[256, 256, 128], metavar=("X", "Y", "Z"),
                        help="volume size in voxels (default: 256 256 128)")
    parser.add_argument("--channels", type=int, default=2, metavar="C",
                        help="number of channels (default: 2)")
    parser.add_argument("--size", nargs=2, type=int, default=[1280, 720], metavar=("W", "H"),
                        help="viewport size in pixels (default: 1280 720)")
    parser.add_argument("--frames", type=int, default=60, metavar="N",
                        help="number of timed frames (default: 60)")
    parser.add_argument("--warmup", type=int, default=5, metavar="W",
                        help="untimed frames rendered first (default: 5)")
    parser.add_argument("--lighting", action="store_true", help="turn volume lighting on")
    parser.add_argument("--attenuation", action="store_true", help="turn depth attenuation on")
    parser.add_argument("--save-png", metavar="PATH", help="write the final frame to this PNG file")
    parser.add_argument("--dpi-scale", type=int, default=100, metavar="S",
                        help="render scale percentage; 200 renders half the width and height (default: 100)")
    parser.add_argument("--build-dir", metavar="PATH",
                        help="directory holding a CMake-built _direct5d module, when direct5d is not pip-installed")
    args = parser.parse_args(argv)

    if min(args.dims) < 1:
        parser.error("--dims must be three positive sizes")
    if args.channels < 1:
        parser.error("--channels must be at least 1")
    if min(args.size) < 1:
        parser.error("--size must be two positive sizes")
    if args.frames < 1:
        parser.error("--frames must be at least 1")
    if args.warmup < 0:
        parser.error("--warmup cannot be negative")
    if args.dpi_scale < 1:
        parser.error("--dpi-scale must be a positive percentage")

    return args


##############################################################################
# Finding the module
##############################################################################

def _holds_module(directory):
    try:
        names = os.listdir(directory)
    except OSError:
        return False
    return any(name.startswith("_direct5d") and name.endswith((".pyd", ".so")) for name in names)


def find_module_dir(build_dir):
    """Return the directory under build_dir that holds the _direct5d module.

    Accepts the module's own directory or the root of the CMake build tree, for
    single-configuration and multi-configuration generators alike.
    """
    candidates = [
        build_dir,
        os.path.join(build_dir, "Release"),
        os.path.join(build_dir, "src", "c", "Python"),
        os.path.join(build_dir, "src", "c", "Python", "Release"),
    ]
    for candidate in candidates:
        if _holds_module(candidate):
            return os.path.abspath(candidate)
    return None


def import_direct5d(build_dir):
    if build_dir:
        module_dir = find_module_dir(build_dir)
        if module_dir is None:
            sys.exit("error: no _direct5d module (.pyd/.so) was found in '%s'" % build_dir)

        # The extension module from the build tree, the package from the sources
        sys.path.insert(0, os.path.join(REPO_ROOT, "src", "python"))
        sys.path.insert(0, module_dir)

    try:
        import direct5d
    except ImportError as error:
        sys.exit("error: cannot import direct5d (%s).\n"
                 "Install it with 'pip install .', or build it with CMake (-DBUILD_PYTHON=ON) and pass "
                 "--build-dir <directory holding the _direct5d module>." % error)
    return direct5d


##############################################################################
# Synthetic volume
##############################################################################

class Lcg:
    """A tiny deterministic generator, the same on every platform and Python."""

    def __init__(self, seed):
        self.state = (seed * 2654435761 + 1013904223) & 0xFFFFFFFF

    def next(self):
        self.state = (self.state * 1664525 + 1013904223) & 0xFFFFFFFF
        return self.state >> 8

    def uniform(self, low, high):
        return low + (high - low) * (self.next() / 16777216.0)


def _draw_ball(volume, dims, center, radius, level_row):
    """Fill a ball with one intensity, a row of voxels at a time.

    level_row is a bytes object of that intensity, at least dims[0] long.
    """
    size_x, size_y, size_z = dims
    cx, cy, cz = center
    radius_sq = radius * radius

    for z in range(max(0, int(cz - radius)), min(size_z, int(cz + radius) + 1)):
        dz_sq = (z + 0.5 - cz) ** 2
        if dz_sq >= radius_sq:
            continue

        slice_radius = math.sqrt(radius_sq - dz_sq)
        slice_offset = z * size_x * size_y

        for y in range(max(0, int(cy - slice_radius)), min(size_y, int(cy + slice_radius) + 1)):
            span_sq = radius_sq - dz_sq - (y + 0.5 - cy) ** 2
            if span_sq <= 0.0:
                continue

            half_span = math.sqrt(span_sq)
            x0 = max(0, int(round(cx - half_span)))
            x1 = min(size_x, int(round(cx + half_span)))
            if x1 > x0:
                start = slice_offset + y * size_x + x0
                volume[start:start + (x1 - x0)] = level_row[:x1 - x0]


def _noise_floor(num_voxels, rng, ceiling):
    """Dim background noise. The tile length is prime, so it never lines up with the rows."""
    tile = bytes(rng.next() % (ceiling + 1) for _ in range(4099))
    return bytearray((tile * (num_voxels // len(tile) + 1))[:num_voxels])


def make_blob_channel(dims, seed):
    """Soft-edged balls of various sizes: nuclei."""
    rng = Lcg(seed)
    size_x, size_y, size_z = dims
    scale = min(dims)

    volume = _noise_floor(size_x * size_y * size_z, rng, 10)
    rows = {level: bytes([level]) * size_x for level in (70, 130, 190, 250)}

    for _ in range(36):
        center = (rng.uniform(0, size_x), rng.uniform(0, size_y), rng.uniform(0, size_z))
        radius = max(1.5, scale * rng.uniform(0.05, 0.13))

        # Nested shells, dim outside and bright in the middle
        for fraction, level in ((1.0, 70), (0.8, 130), (0.58, 190), (0.34, 250)):
            _draw_ball(volume, dims, center, radius * fraction, rows[level])

    return volume


def make_filament_channel(dims, seed):
    """Wandering tubes that cross the volume: filaments."""
    rng = Lcg(seed)
    size_x, size_y, size_z = dims
    scale = min(dims)

    volume = _noise_floor(size_x * size_y * size_z, rng, 8)
    rows = {level: bytes([level]) * size_x for level in (90, 230)}

    tube_radius = max(1.0, scale * 0.016)
    num_steps = int(2.5 * max(dims) / max(1.0, tube_radius))

    for _ in range(14):
        start = [rng.uniform(0, size) for size in dims]
        end = [rng.uniform(0, size) for size in dims]
        amplitude = [rng.uniform(0.03, 0.12) * size for size in dims]
        frequency = [rng.uniform(1.0, 3.0) for _ in dims]
        phase = [rng.uniform(0.0, 2.0 * math.pi) for _ in dims]

        for level, fraction in ((90, 1.0), (230, 0.55)):
            for step in range(num_steps + 1):
                t = step / num_steps
                center = tuple(
                    start[a] + (end[a] - start[a]) * t
                    + amplitude[a] * math.sin(2.0 * math.pi * frequency[a] * t + phase[a])
                    for a in range(3))
                _draw_ball(volume, dims, center, tube_radius * fraction, rows[level])

    return volume


def make_volume(dims, channels):
    """Return channels * Z * Y * X bytes, ordered as a C-order (C, Z, Y, X) array."""
    volume = bytearray()
    for channel in range(channels):
        make_channel = make_filament_channel if channel % 2 else make_blob_channel
        volume += make_channel(dims, 1000 + 17 * channel)
    return volume


##############################################################################
# Reporting
##############################################################################

def cpu_model():
    """A readable CPU name; platform.processor() is terse (or empty) on some systems."""
    name = ""
    try:
        system = platform.system()
        if system == "Windows":
            import winreg
            with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE,
                                r"HARDWARE\DESCRIPTION\System\CentralProcessor\0") as key:
                name = winreg.QueryValueEx(key, "ProcessorNameString")[0]
        elif system == "Darwin":
            name = subprocess.run(["sysctl", "-n", "machdep.cpu.brand_string"], capture_output=True,
                                  text=True, timeout=5, check=False).stdout
        elif system == "Linux":
            with open("/proc/cpuinfo", encoding="utf-8", errors="replace") as cpuinfo:
                for line in cpuinfo:
                    if line.lower().startswith("model name"):
                        name = line.split(":", 1)[1]
                        break
    except Exception:
        name = ""

    return " ".join(name.split()) or platform.processor() or "unknown"


def percentile(sorted_values, fraction):
    """Nearest-rank percentile of an ascending list."""
    rank = max(1, math.ceil(fraction * len(sorted_values)))
    return sorted_values[rank - 1]


class Report:
    def __init__(self):
        self.width = 22

    def title(self, text):
        print()
        print(text)
        print("-" * len(text))

    def row(self, label, value):
        print("  %-*s %s" % (self.width, label + ":", value))


def on_off(flag):
    return "on" if flag else "off"


def frame_is_blank(pixels):
    """True if every pixel of an RGBA frame has the same color."""
    return all(len(set(pixels[offset::4])) <= 1 for offset in range(3))


##############################################################################
# Benchmark
##############################################################################

def main(argv=None):
    args = parse_args(argv)
    direct5d = import_direct5d(args.build_dir)

    try:
        import numpy
    except ImportError:
        numpy = None

    dims = tuple(args.dims)
    width, height = args.size
    num_voxels = dims[0] * dims[1] * dims[2] * args.channels

    report = Report()
    print("direct5d benchmark (direct5d %s)" % direct5d.__version__)

    report.title("System")
    report.row("OS", "%s %s (%s)" % (platform.system(), platform.release(), platform.version()))
    report.row("Platform", platform.platform())
    report.row("Architecture", platform.machine() or "unknown")
    report.row("CPU", cpu_model())
    report.row("Python", "%s (%s)" % (platform.python_version(), platform.python_implementation()))
    report.row("NumPy", numpy.__version__ if numpy is not None else "not installed (using bytes)")

    try:
        viewer = direct5d.Viewer(width, height, dpi_scale=args.dpi_scale)
    except (RuntimeError, ValueError, OSError) as error:
        report.row("GPU backend", direct5d.default_backend_name())
        print()
        print("error: the viewer could not be created: %s" % error)
        return 1

    with viewer:
        report.row("GPU backend", viewer.backend_name)

        if viewer.backend_name == "Null" or not viewer.is_open:
            print()
            print("SKIPPED: this platform has no GPU backend yet (backend '%s'), so there is nothing to "
                  "benchmark." % viewer.backend_name)
            return 0

        render_width, render_height = viewer.capture_size

        report.title("Configuration")
        report.row("Viewport", "%dx%d" % (width, height))
        report.row("DPI scale", "%d%% (renders %dx%d)" % (args.dpi_scale, render_width, render_height))
        report.row("Volume", "%dx%dx%d voxels" % dims)
        report.row("Channels", "%d (%.1f MiB of 8-bit voxels)" % (args.channels, num_voxels / 1048576.0))
        report.row("Lighting", on_off(args.lighting))
        report.row("Attenuation", on_off(args.attenuation))

        # Synthetic data (not part of any timing below)
        start = time.perf_counter()
        voxels = make_volume(dims, args.channels)
        generate_ms = (time.perf_counter() - start) * 1000.0

        viewer.init_volume(dims, num_channels=args.channels)

        # Upload: the transpose into the renderer's layout and the GPU textures
        start = time.perf_counter()
        if numpy is not None:
            array = numpy.frombuffer(voxels, dtype=numpy.uint8).reshape(
                (args.channels, dims[2], dims[1], dims[0]))
            viewer.load_volume(array)
        else:
            viewer.load_volume_bytes(voxels)
        upload_ms = (time.perf_counter() - start) * 1000.0

        for channel in range(args.channels):
            viewer.set_transfer_function(channel, color=CHANNEL_COLORS[channel % len(CHANNEL_COLORS)])

        viewer.set_lighting(args.lighting)
        viewer.set_attenuation(args.attenuation)
        viewer.set_background_color(0.0, 0.0, 0.0)
        viewer.show_widget(False)
        viewer.show_frame_number(False)
        viewer.show_scale_bar(False)

        # Start from a three-quarter view rather than straight down the z axis
        viewer.rotate_world(math.radians(-25.0), math.radians(30.0), 0.0)
        spin_step = math.radians(SPIN_STEP_DEGREES)

        # Warm-up: shader compilation, first use of every resource
        start = time.perf_counter()
        for _ in range(args.warmup):
            viewer.rotate_world(0.0, spin_step, 0.0)
            viewer.render()
        warmup_ms = (time.perf_counter() - start) * 1000.0

        # The timed spin. render() returns only once the frame has been read
        # back, i.e. after the GPU has finished drawing it.
        frame_ms = []
        for _ in range(args.frames):
            start = time.perf_counter()
            viewer.rotate_world(0.0, spin_step, 0.0)
            viewer.render()
            frame_ms.append((time.perf_counter() - start) * 1000.0)

        final_frame = viewer.capture_bytes()
        blank = frame_is_blank(final_frame)

        ordered = sorted(frame_ms)
        average = statistics.fmean(frame_ms)

        report.title("Results")
        report.row("Volume generation", "%.1f ms (not timed below)" % generate_ms)
        report.row("Volume upload", "%.1f ms" % upload_ms)
        report.row("Warmup", "%.1f ms (%d frames)" % (warmup_ms, args.warmup))
        report.row("Measured frames", "%d (%.0f degree spin)" % (args.frames, args.frames * SPIN_STEP_DEGREES))
        report.row("Avg ms/frame", "%.3f" % average)
        report.row("Median ms/frame", "%.3f" % statistics.median(frame_ms))
        report.row("P95 ms/frame", "%.3f" % percentile(ordered, 0.95))
        report.row("Min/Max ms/frame", "%.3f / %.3f" % (ordered[0], ordered[-1]))
        report.row("Avg FPS", "%.1f" % (1000.0 / average if average > 0.0 else float("inf")))
        report.row("Final frame", "%dx%d RGBA, %s" % (render_width, render_height,
                                                      "BLANK" if blank else "not blank"))

        if args.save_png:
            viewer.save_png(args.save_png)
            report.row("Saved PNG", os.path.abspath(args.save_png))

    if blank:
        print()
        print("error: the final frame is a single flat color; the renderer drew nothing.")
        return 1

    return 0


if __name__ == "__main__":
    sys.exit(main())
