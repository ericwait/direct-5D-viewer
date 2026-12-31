////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "Global/Vec.h"
#include "Messages/MessageQueue.h"
#include "Messages/ReturnQueue.h"
#include "Rhi/IGpuDevice.h"

// Nothing in D3dLib includes an OS header, but a client may have included
// Windows.h first; keep its min/max macros out of everything that follows.
#undef max
#undef min

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class Renderer;
class Camera;
class OrthoCamera;
class TextCamera;
class SceneNode;

// All of the state belonging to a single viewer instance: the renderer, its
// cameras, both message queues and the animation flags.
//
// Nothing in D3dLib is global, so any number of ViewerContext instances can
// coexist in one process. The owner (StandaloneApp's WinMain or the MEX
// session) decides the lifetime and hands a reference to whoever needs it.
//
// Threading: the queues are internally synchronized and rendererInit is
// atomic. Everything else belongs to the render thread once it is running.
class ViewerContext
{
public:
	ViewerContext();
	~ViewerContext();

	// Owns the queues (mutexes, condition variables), so it can be neither copied nor moved
	ViewerContext(const ViewerContext&) = delete;
	ViewerContext& operator=(const ViewerContext&) = delete;
	ViewerContext(ViewerContext&&) = delete;
	ViewerContext& operator=(ViewerContext&&) = delete;

	// Creates the renderer and cameras. nativeWindowHandle is the platform's
	// opaque window handle (an HWND on Windows; may be null for a windowless
	// composition swap chain). device is the GPU backend to render through;
	// null selects the platform default. Returns 0 on success and a negative
	// value on failure.
	long initRenderResources(const std::string& rootDir, Vec<int> viewportSize, void* nativeWindowHandle,
		std::unique_ptr<IGpuDevice> device = nullptr);

	// Destroys the renderer, cameras and per-frame polygon roots. Safe to call
	// repeatedly and when nothing was ever initialized.
	void shutdownRenderResources();

	// Queue an error for the client side, tagged with where it was raised
	void addErrorMessage(const std::string& message, const char* file, int line);
	// As above for a platform error code (an HRESULT on Windows), which is
	// expanded to the system's description where one is available.
	void addHrErrorMessage(long code, const char* file, int line);

	// Render resources
	std::unique_ptr<Renderer> renderer;
	std::unique_ptr<Camera> cameraDefaultMesh;
	std::unique_ptr<OrthoCamera> cameraWidget;
	std::unique_ptr<TextCamera> cameraText;

	// Client -> render thread commands, and render thread -> client replies
	MessageQueue msgQueueToDirectX{true};
	ReturnQueue msgQueueToMex;

	// Set once the render thread is ready to accept commands
	std::atomic<bool> rendererInit{false};

	// Animation and capture state (render thread)
	bool updateShaders{true};
	bool play{false};
	bool rotate{false};
	bool capture{false};
	float framesPerSec{5.0f};

	// Per-frame parent nodes for polygons; the nodes are owned by the scene graph
	std::vector<SceneNode*> polygonRootNodes;

	// Installed by the windowing layer so a resize request can reach the window
	// without D3dLib knowing about HWNDs. Arguments are client width and height.
	std::function<void(int, int)> onSetWindowSize;
};
