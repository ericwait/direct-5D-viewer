////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#include "MexSession.h"
#include "WindowContext.h"

MexSession::MexSession()
	: viewer(std::make_unique<ViewerContext>()), windowCtx(std::make_unique<WindowContext>())
{
	windowCtx->viewer = viewer.get();
}

// Out of line so that WindowContext can stay forward-declared in the header
MexSession::~MexSession() = default;

MexSession& getMexSession()
{
	// Constructed on first use and destroyed when the MEX dll unloads
	static MexSession session;
	return session;
}
