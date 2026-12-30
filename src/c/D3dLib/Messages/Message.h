#pragma once

#include "Global/Vec.h"
#include "D3d/Renderer.h"

class ViewerContext;

class Message
{
public:
	friend class MessageQueue;

	virtual ~Message(){};

protected:
	Message(){}

	// Runs on the render thread against the viewer whose queue this message was pushed to
	virtual bool process(ViewerContext& ctx) = 0;
};
