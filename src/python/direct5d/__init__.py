# Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
# All rights reserved.
#
# Redistribution and use in source and binary forms, with or without
# modification, are permitted under the terms of the BSD 3-Clause License.
# See the LICENSE file in the project root for full license text.

"""Offscreen GPU volume rendering of 5-D (x, y, z, channel, time) images.

    import direct5d

    with direct5d.Viewer(1280, 720) as viewer:
        viewer.init_volume((256, 256, 128), num_channels=2)
        viewer.load_volume(volume)          # uint8, shaped (C, Z, Y, X)
        viewer.set_transfer_function(0, color=(0.0, 1.0, 0.0))
        viewer.set_transfer_function(1, color=(1.0, 0.0, 1.0))
        viewer.rotate_world(0.3, 0.5, 0.0)
        image = viewer.capture()            # (H, W, 4) uint8 NumPy array
        viewer.save_png("frame.png")

The viewer has no window: it renders into an offscreen target on whatever GPU
backend the platform provides (``viewer.backend_name``). NumPy is optional;
``load_volume_bytes()`` and ``capture_bytes()`` work with plain bytes.
"""

import importlib.util as _importlib_util
import os as _os
from pathlib import Path as _Path

if _importlib_util.find_spec(__name__ + "._direct5d") is not None:
    # Installed package: the extension module lives inside it
    from . import _direct5d
else:
    # Development build: _direct5d was built by CMake into a directory that
    # the caller put on sys.path (see scripts/benchmark.py --build-dir)
    import _direct5d

__version__ = "0.1.0"

__all__ = ["Viewer", "default_backend_name", "shader_dir", "__version__"]

default_backend_name = _direct5d.default_backend_name


def _find_shader_dir():
    """Return the folder holding the shader sources the viewer loads.

    That is the ``Shaders`` folder bundled beside the extension module, or, for
    a module used straight from a source checkout, ``src/c/D3dLib/Shaders``.
    Raises FileNotFoundError when neither exists.
    """
    module_dir = _Path(_direct5d.__file__).resolve().parent
    package_dir = _Path(__file__).resolve().parent

    candidates = [
        module_dir / "Shaders",
        package_dir / "Shaders",
        # src/python/direct5d/__init__.py -> the repository root
        package_dir.parents[2] / "src" / "c" / "D3dLib" / "Shaders",
    ]
    for candidate in candidates:
        if candidate.is_dir():
            return str(candidate)

    raise FileNotFoundError(
        "the direct5d shader sources were not found; looked in: "
        + ", ".join(str(candidate) for candidate in candidates)
    )


shader_dir = _find_shader_dir


class Viewer(_direct5d.Viewer):
    __doc__ = _direct5d.Viewer.__doc__

    def __init__(self, width=1280, height=720, shader_dir="", dpi_scale=100):
        """Create an offscreen viewer.

        width, height -- viewport size in pixels.
        shader_dir -- folder holding the shader sources; the bundled one by default.
        dpi_scale -- percentage by which the rendered frame is reduced: 100
            renders width x height pixels, 200 renders (width/2) x (height/2).
        """
        if shader_dir:
            resolved = _os.fspath(shader_dir)
        elif default_backend_name() == "Null":
            # Nothing can be rendered, so no shaders are needed either
            resolved = ""
        else:
            resolved = _find_shader_dir()

        super().__init__(width, height, resolved, dpi_scale)
