#pragma once
#include "Messages/Message.h"
#include "Messages/RenderMessages.h"

#include "D3d/Renderer.h"

#include <set>

// Basic view messages
class MessageSetDpiScale : public Message
{
public:

	MessageSetDpiScale(int scale) : scale(scale) {}

protected:
	bool process(ViewerContext& ctx) override;

private:
	int scale;
};


class MessageResetView: public Message
{
public:
	MessageResetView(){};

protected:
	bool process(ViewerContext& ctx) override;
};


class MessageSetViewOrigin: public Message
{
public:
	MessageSetViewOrigin(Vec<float> origin) : origin(origin){}

protected:
	bool process(ViewerContext& ctx) override;

private:
	Vec<float> origin;
};


class MessageSetViewRotation: public Message
{
public:
	MessageSetViewRotation(Vec<double> axis, double angle) : axis(axis), angle(angle){}

protected:
	bool process(ViewerContext& ctx) override;

private:
	Vec<double> axis;
	double angle;
};


class MessageSetWorldRotation: public Message
{
public:
	MessageSetWorldRotation(Vec<double> axis, double angle) : axis(axis), angle(angle){}

protected:
	bool process(ViewerContext& ctx) override;

private:
	Vec<double> axis;
	double angle;
};


class MessageSetFrontClipPlane: public Message
{
public:
	MessageSetFrontClipPlane(float clipDistance) : clipDistance(clipDistance){}

protected:
	bool process(ViewerContext& ctx) override;

private:
	float clipDistance;
};


// Ask the windowing layer to resize the client area. D3dLib never touches the
// window itself: this forwards to ViewerContext::onSetWindowSize.
class MessageSetWindowSize: public Message
{
public:
	MessageSetWindowSize(int width, int height) : width(width), height(height){}

protected:
	bool process(ViewerContext& ctx) override;

private:
	int width;
	int height;
};


// Show/Hide GUI elements
class MessageShowFrame: public Message
{
public:
	MessageShowFrame(bool visible) : visible(visible){}

protected:
	bool process(ViewerContext& ctx) override;

private:
	bool visible;
};


class MessageShowLabels: public Message
{
public:
	MessageShowLabels(bool visible) : visible(visible){}

protected:
	bool process(ViewerContext& ctx) override;

private:
	bool visible;
};


class MessageShowScale: public Message
{
public:
	MessageShowScale(bool visible) : visible(visible){}

protected:
	bool process(ViewerContext& ctx) override;

private:
	bool visible;
};


// Color settings
class MessageSetBackgroundColor: public Message
{
public:
	MessageSetBackgroundColor(Vec<float> color): color(color) {}

protected:
	bool process(ViewerContext& ctx) override;

private:
	Vec<float> color;
};

class MessageSetBorderColor: public Message
{
public:
	MessageSetBorderColor(Vec<float> color): color(color) {}

protected:
	bool process(ViewerContext& ctx) override;

private:
	Vec<float> color;
};


class MessageSetObjectColor: public Message
{
public:
	MessageSetObjectColor(GraphicObjectTypes type, Vec<float> color) : type(type), color(color){}

protected:
	bool process(ViewerContext& ctx) override;

private:
	GraphicObjectTypes type;
	Vec<float> color;
};


// Camera move messages
class MessageMoveCamera: public Message
{
public:
	MessageMoveCamera(Vec<double> delta) : delta(Vec<float>(delta)){}

protected:
	bool process(ViewerContext& ctx) override;

private:
	Vec<float> delta;
};


// Graphics visibility selection
class MessageShowPolys: public Message
{
public:
	MessageShowPolys(bool visible): visible(visible) {}

	void setPoly(int index);

protected:
	bool process(ViewerContext& ctx) override;

private:
	bool visible;

	std::set<int> indices;
};


class MessageShowObjectType: public Message
{
public:
	MessageShowObjectType(GraphicObjectTypes type, bool visible) : type(type), visible(visible){}

protected:
	bool process(ViewerContext& ctx) override;

private:
	GraphicObjectTypes type;
	bool visible;
};


// Polygon visualization settings
class MessageSetPolyWireframe: public Message
{
public:
	MessageSetPolyWireframe(bool wireframe) : wireframe(wireframe){}

protected:
	bool process(ViewerContext& ctx) override;

private:
	bool wireframe;
};


class MessageSetPolyLighting: public Message
{
public:
	MessageSetPolyLighting(bool lightingOn) : lightingOn(lightingOn){}

protected:
	bool process(ViewerContext& ctx) override;

private:
	bool lightingOn;
};


// Texture visualization messages
class MessageUpdateTransferFcn: public Message
{
public:
	MessageUpdateTransferFcn(GraphicObjectTypes type, int channel) : type(type), channel(channel){}

	void setTransferFcn(Vec<float> transferFcnIn);
	void setRange(Vec<float> rangeIn);
	void setColor(Vec<float> colorIn, float alphaIn);

protected:
	bool process(ViewerContext& ctx) override;

private:
	GraphicObjectTypes type;
	int channel;

	Vec<float> transferFcn;
	Vec<float> range;

	Vec<float> color;
	float alpha;
};


class MessageSetTextureLighting: public Message
{
public:
	MessageSetTextureLighting(GraphicObjectTypes type, bool lightingOn) : type(type), lightingOn(lightingOn){};

protected:
	bool process(ViewerContext& ctx) override;

private:
	GraphicObjectTypes type;
	bool lightingOn;
};


class MessageSetTextureAttenuation: public Message
{
public:
	MessageSetTextureAttenuation(GraphicObjectTypes type, bool attenuate) : type(type), attenuate(attenuate){};

protected:
	bool process(ViewerContext& ctx) override;

private:
	GraphicObjectTypes type;
	bool attenuate;
};
