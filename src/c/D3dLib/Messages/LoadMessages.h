#pragma once
#include "Messages/Message.h"
#include "Messages/RenderMessages.h"

#include "QueuePolygon.h"

// Control messages
class MessageClose: public Message
{
public:
	MessageClose(){}

protected:
	bool process(ViewerContext& ctx) override{return false;}
};


// Volume setup and load messages
class MessageInitVolume: public Message
{
public:
	MessageInitVolume(int numFrames, int numChannels, Vec<size_t> dims, Vec<float> physSize, bool columnMajor);

protected:
	bool process(ViewerContext& ctx) override;

private:
	bool columnMajor;

	int numChannels;
	int numFrames;

	Vec<size_t> dims;
	Vec<float> physicalSize;
};


class MessageLoadTextureFrame: public Message
{
public:
	MessageLoadTextureFrame(GraphicObjectTypes type, int frame, unsigned char* data);

protected:
	bool process(ViewerContext& ctx) override;

private:
	GraphicObjectTypes textureType;
	int frame;

	unsigned char* imageData;
};

class MessageClearTextureFrame: public Message
{
public:
    MessageClearTextureFrame(GraphicObjectTypes type, int frame);

protected:
    bool process(ViewerContext& ctx) override;

private:
    GraphicObjectTypes textureType;
    int frame;
};


class MessageLoadTexture: public Message
{
public:
	MessageLoadTexture(GraphicObjectTypes inType, unsigned char* inData);

protected:
	bool process(ViewerContext& ctx) override;

private:
	GraphicObjectTypes textureType;

	unsigned char* imageData;
};

class MessageClearAllTexture: public Message
{
public:
    MessageClearAllTexture(GraphicObjectTypes inType);

protected:
    bool process(ViewerContext& ctx) override;

private:
    GraphicObjectTypes textureType;
};


// Polygon handling
class MessageLoadPolys : public Message
{
public:
	MessageLoadPolys(size_t numPolys);
	virtual ~MessageLoadPolys();

	void addPoly(QueuePolygon* newPolygon);

protected:
	bool process(ViewerContext& ctx) override;

private:
	std::vector<QueuePolygon*> polygons;
};


class MessageDeletePoly : public Message
{
public:
	MessageDeletePoly(int index) : index(index){}

protected:
	bool process(ViewerContext& ctx) override;

private:
	int index;
};


class MessageDeleteAllPolys : public Message
{
public:
	MessageDeleteAllPolys(){}

protected:
	bool process(ViewerContext& ctx) override;
};
