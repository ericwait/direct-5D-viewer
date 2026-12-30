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

#undef max
#undef min

#include <DirectXMath.h>

#include <chrono>
#include <string>

class ViewerContext;

// Everything belonging to one viewer window: the Win32 handles, the viewer it
// displays and the input/timer state of its message loop.
//
// A pointer to this struct is stored in the window's GWLP_USERDATA slot, so
// wndProc needs no globals or static locals and several windows can coexist.
// The struct must outlive the window and must not move while the window exists.
struct WindowContext
{
	// Viewer shown in this window (non-owning). Must be set before messageLoop().
	ViewerContext* viewer{nullptr};

	// Module that registers the window class (the exe, or the MEX dll)
	HINSTANCE hInstance{NULL};

	HWND hwnd{NULL};

	// Optional manual-reset event that asks the message loop to exit (non-owning)
	HANDLE termEvent{NULL};

	// Directory containing the Shaders folder
	std::string rootDir;

	// Initial client-area size
	unsigned int windowWidth{1280};
	unsigned int windowHeight{720};

	// Mouse/keyboard interaction state (wndProc)
	bool leftButtonDown{false};
	bool shiftDown{false};
	bool ctrlDown{false};
	bool altDown{false};
	int previousMouseX{0};
	int previousMouseY{0};
	DirectX::XMMATRIX previousWorldRotation{DirectX::XMMatrixIdentity()};
	float previousPeel{1.0f};
	bool minimized{false};
	bool hullsOn{true};
	bool widgetOn{true};

	// Animation timers (updateTime) and spin-capture progress (updateCapture)
	std::chrono::steady_clock::time_point lastTimeUpdate{};
	std::chrono::steady_clock::time_point lastRotateUpdate{};
	std::chrono::steady_clock::time_point lastShaderUpdate{};
	bool timersInitialized{false};
	int curAngle{0};
};
