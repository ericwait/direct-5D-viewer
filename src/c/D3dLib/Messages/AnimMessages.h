#pragma once
#include "Messages/Message.h"
#include "Messages/RenderMessages.h"

#include "Global/ViewerContext.h"

#include <string>

// TODO: Local message handling in the directx window could still cause a render, is this a problem?
// Let mex take/release control of the render loop
class MessageTakeControl: public Message
{
public:
	MessageTakeControl(){}

protected:
	bool process(ViewerContext& ctx) override
	{
		if ( !ctx.renderer )
			return false;

		ctx.renderer->setRendering(false);
		return true;
	}
};


class MessageReleaseControl: public Message
{
public:
	MessageReleaseControl(){}

protected:
	bool process(ViewerContext& ctx) override
	{
		if ( !ctx.renderer )
			return false;

		ctx.renderer->setRendering(true);
		ctx.renderer->forceUpdate();

		return true;
	}
};


// Movie play settings
class MessageSetPlayMovie: public Message
{
public:
	MessageSetPlayMovie(bool playing) : playing(playing){}

protected:
	bool process(ViewerContext& ctx) override
	{
		ctx.play = playing;
		return true;
	}

private:
	bool playing;
};


class MessageSetSpinning: public Message
{
public:
	MessageSetSpinning(bool spinning) : spinning(spinning){}

protected:
	bool process(ViewerContext& ctx) override
	{
		ctx.rotate = spinning;
		return true;
	}

private:
	bool spinning;
};


class MessageSetMovieFrame: public Message
{
public:
	MessageSetMovieFrame(int frame) : frame(frame){}

protected:
	bool process(ViewerContext& ctx) override;

private:
	int frame;
};


// Movie capture settings
class MessageSetCapturePath: public Message
{
public:
	MessageSetCapturePath(const std::string& path, const std::string& filename)
		: path(path), filename(filename)
	{}

protected:
	bool process(ViewerContext& ctx) override;

private:
	std::string path;
	std::string filename;
};


class MessageSetCaptureSize: public Message
{
public:
	MessageSetCaptureSize(int width, int height) : captureSize(width,height,1){}

protected:
	bool process(ViewerContext& ctx) override;

private:
	Vec<int> captureSize;
};


class MessageCaptureWindow: public Message
{
public:
	struct BMPData
	{
		int width;
		int height;

		unsigned char* data;
	};

	MessageCaptureWindow(BMPData* outData = NULL) : outData(outData){}

protected:
	bool process(ViewerContext& ctx) override;

private:
	BMPData* outData;
};


class MessageCaptureSpinMovie: public Message
{
public:
	MessageCaptureSpinMovie(){};

protected:
	bool process(ViewerContext& ctx) override;
};
