////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "Global/ViewerContext.h"
#include "Global/Defines.h"

#include <Windows.h>

#undef max
#undef min

#include <memory>

struct WindowContext;

// The one viewer session of the MEX module.
//
// MATLAB calls mexFunction() through a stateless C ABI, so the state that has
// to survive between calls needs a home with static storage duration. This
// class is that home, and getMexSession() is the only way to reach it. It is
// deliberately confined to src/c/Mex: D3dLib and D3dWindow know nothing about
// it and only ever see the ViewerContext / WindowContext they are handed.
class MexSession
{
public:
	MexSession();
	~MexSession();

	MexSession(const MexSession&) = delete;
	MexSession& operator=(const MexSession&) = delete;

	// Engine state. Always valid: the queues must accept commands before 'Init'
	// and after 'Close', exactly as MATLAB may issue them.
	std::unique_ptr<ViewerContext> viewer;

	// Window state for the running render thread; replaced on each 'Init'
	std::unique_ptr<WindowContext> windowCtx;

	// Render thread bookkeeping
	HANDLE termEvent{NULL};
	HANDLE messageLoopHandle{NULL};
	DWORD threadID{0};
};

MexSession& getMexSession();

// Registered with mexAtExit (implemented in Viewer.cpp)
extern "C" __declspec(dllexport) void exitFunc();
