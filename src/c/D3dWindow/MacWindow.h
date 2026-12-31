////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

// Native macOS (Cocoa + Metal) window for a viewer.
//
// This header is plain C++; the Objective-C++ implementation is MacWindow.mm.

#pragma once

#include <string>

class ViewerContext;

// Opens a window showing viewer and runs its event / render loop until the
// window is closed, the application quits, or a close message arrives on the
// viewer's command queue. Must be called on the main thread (an AppKit rule).
//
// rootDir is the directory that contains the Shaders folder; width and height
// are the initial size of the window's content, in points. Messages already
// waiting on viewer.msgQueueToDirectX are processed once the window is up.
//
// The render resources of viewer are created here and released again before
// returning. Returns 0 on a normal exit and non-zero if the window or the
// renderer could not be created.
int runMacWindow(ViewerContext& viewer, const std::string& rootDir, unsigned int width = 1280, unsigned int height = 720);
