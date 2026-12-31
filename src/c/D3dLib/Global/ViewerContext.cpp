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

#include <string>

#ifdef _WIN32
#include <comdef.h>
#endif

namespace
{
	// The only place a platform error code is turned into text
	std::string describeErrorCode(long code)
	{
#ifdef _WIN32
		_com_error err(static_cast<HRESULT>(code));
		const TCHAR* errMsg = err.ErrorMessage();
		if ( errMsg == nullptr )
			return std::string();

#ifdef UNICODE
		std::string narrow;
		for ( const TCHAR* c = errMsg; *c != 0; ++c )
			narrow += (*c < 0x80) ? static_cast<char>(*c) : '?';
		return narrow;
#else
		return std::string(errMsg);
#endif
#else
		return "Error code " + std::to_string(code);
#endif
	}
}

// Defined here (not defaulted in the header) so the unique_ptr members can be
// declared against forward-declared types.
ViewerContext::ViewerContext() = default;

ViewerContext::~ViewerContext()
{
	shutdownRenderResources();
}

long ViewerContext::initRenderResources(const std::string& rootDir, Vec<int> viewportSize, void* nativeWindowHandle,
	std::unique_ptr<IGpuDevice> device)
{
	// Never stack a second renderer on top of a live one
	shutdownRenderResources();

	Vec<float> eye = Vec<float>(0.0f, 0.0f, -3.0f);
	Vec<float> look = Vec<float>(0.0f, 0.0f, 0.0f);
	Vec<float> up = Vec<float>(0.0f, 1.0f, 0.0f);

	renderer = std::make_unique<Renderer>(this, std::move(device));
	long result = renderer->init(rootDir, viewportSize, nativeWindowHandle);
	if ( result < 0 )
		return result;

	cameraDefaultMesh = std::make_unique<Camera>(eye, look, up, viewportSize);
	cameraWidget = std::make_unique<OrthoCamera>(eye, look, up, viewportSize);
	cameraText = std::make_unique<TextCamera>(eye, look, up, viewportSize);

	return 0;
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

void ViewerContext::addHrErrorMessage(long code, const char* file, int line)
{
	std::string msg = describeErrorCode(code);
	msg += " With val: ";
	msg += std::to_string(code);
	msg += " In file:";
	msg += (file != nullptr) ? file : "<unknown>";
	msg += " line ";
	msg += std::to_string(line);

	msgQueueToMex.addErrorMessage(msg);
}
