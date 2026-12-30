////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#pragma once
#include <Windows.h>

struct WindowContext;

// Registers the window class (if needed), creates the window described by
// winCtx and initializes the render resources of winCtx.viewer for it.
// On success winCtx.hwnd is valid and winCtx.viewer->onSetWindowSize is wired.
HRESULT windowInit(HINSTANCE hInstance, int nCmdShow, WindowContext& winCtx);

// Undoes windowInit: releases the viewer's render resources, then destroys the window.
void windowShutdown(WindowContext& winCtx);
