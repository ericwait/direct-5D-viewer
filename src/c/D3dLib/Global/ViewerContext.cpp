////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#include "Global/ViewerContext.h"

#include "D3d/Camera.h"
#include "D3d/Renderer.h"
#include "D3d/SceneNode.h"

#include <comdef.h>

// Defined here (not defaulted in the header) so the unique_ptr members can be
// declared against forward-declared types.
ViewerContext::ViewerContext() = default;

ViewerContext::~ViewerContext()
{
	shutdownRenderResources();
}

long ViewerContext::initRenderResources(const std::string& rootDir, Vec<int> viewportSize, void* hwnd)
{
	// Never stack a second renderer on top of a live one
	shutdownRenderResources();

	Vec<float> eye = Vec<float>(0.0f, 0.0f, -3.0f);
	Vec<float> look = Vec<float>(0.0f, 0.0f, 0.0f);
	Vec<float> up = Vec<float>(0.0f, 1.0f, 0.0f);

	renderer = std::make_unique<Renderer>(this);
	HRESULT hr = renderer->init(rootDir, viewportSize, (HWND)hwnd);
	if ( FAILED(hr) )
		return hr;

	cameraDefaultMesh = std::make_unique<Camera>(eye, look, up, viewportSize);
	cameraWidget = std::make_unique<OrthoCamera>(eye, look, up, viewportSize);
	cameraText = std::make_unique<TextCamera>(eye, look, up, viewportSize);

	return S_OK;
}

void ViewerContext::shutdownRenderResources()
{
	// These point into the scene graph that the renderer is about to destroy
	polygonRootNodes.clear();

	renderer.reset();
	cameraDefaultMesh.reset();
	cameraWidget.reset();
	cameraText.reset();

	rendererInit = false;
}

void ViewerContext::addErrorMessage(const std::string& message, const char* file, int line)
{
	std::string msg = message;
	msg += " In file:";
	msg += (file != nullptr) ? file : "<unknown>";
	msg += " line ";
	msg += std::to_string(line);

	msgQueueToMex.addErrorMessage(msg);
}

void ViewerContext::addHrErrorMessage(HRESULT hr, const char* file, int line)
{
	_com_error err(hr);
	LPCTSTR errMsg = err.ErrorMessage();

	std::string msg = (errMsg != nullptr) ? errMsg : "";
	msg += " With val: ";
	msg += std::to_string(static_cast<long>(hr));
	msg += " In file:";
	msg += (file != nullptr) ? file : "<unknown>";
	msg += " line ";
	msg += std::to_string(line);

	msgQueueToMex.addErrorMessage(msg);
}
