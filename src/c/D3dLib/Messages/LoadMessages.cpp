#include "Messages/LoadMessages.h"
#include "Messages/LoadData.h"
#include "Messages/MessageHelpers.h"

#include "D3d/VolumeInfo.h"

#include "Global/ViewerContext.h"
#include "Global/Defines.h"
#include "D3d/Camera.h"
#include "D3d/SceneNode.h"
#include "Global/ErrorMsg.h"


MessageInitVolume::MessageInitVolume(int numFrames, int numChannels, Vec<size_t> dims, Vec<float> physSize, bool columnMajor)
	: numFrames(numFrames), numChannels(numChannels), dims(dims), physicalSize(physSize), columnMajor(columnMajor)
{}

bool MessageInitVolume::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	ctx.polygonRootNodes.clear();

	if ( !initVolume(ctx, numFrames, numChannels, dims, physicalSize, columnMajor) )
	{
		sendErrMessage(ctx, "Failed to initialize the volume!");
		return false;
	}

	return true;
}



MessageLoadTextureFrame::MessageLoadTextureFrame(GraphicObjectTypes type, int frame, unsigned char* data)
	: textureType(type), frame(frame), imageData(data)
{}

bool MessageLoadTextureFrame::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	const VolumeInfo* info = ctx.renderer->getVolumeInfo();
	if ( !info )
	{
		sendErrMessage(ctx, "Must initialize volume first with InitVolume!");
		return false;
	}

	if ( !loadTextureFrame(ctx, textureType, frame, imageData) )
	{
		sendErrMessage(ctx, "Failed to load the texture frame!");
		return false;
	}

	//TODO: Should we also set visibility here?

	return true;
}



MessageClearTextureFrame::MessageClearTextureFrame(GraphicObjectTypes type, int frame)
	: textureType(type), frame(frame)
{}

bool MessageClearTextureFrame::process(ViewerContext& ctx)
{
	if(!ctx.renderer)
		return false;

	clearTextureFrame(ctx, frame, textureType);
	return true;
}



MessageClearAllTexture::MessageClearAllTexture(GraphicObjectTypes inType)
	: textureType(inType)
{}


bool MessageClearAllTexture::process(ViewerContext& ctx)
{
	if(!ctx.renderer)
		return false;

	clearAllTextures(ctx, textureType);
	return true;
}




MessageLoadTexture::MessageLoadTexture(GraphicObjectTypes inType, unsigned char* inData)
	: textureType(inType), imageData(inData)
{}

bool MessageLoadTexture::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	const VolumeInfo* info = ctx.renderer->getVolumeInfo();
	if ( !info )
	{
		sendErrMessage(ctx, "Must initialize volume first with InitVolume!");
		return false;
	}

	if ( !loadVolumeTexture(ctx, imageData, textureType) )
	{
		sendErrMessage(ctx, "Failed to load the volume texture!");
		return false;
	}

	// Reset visibility for all volume types (assumes they are at the end of the list
	for ( int i=GraphicObjectTypes::OriginalVolume; i < GraphicObjectTypes::NumGO; ++i )
		setObjectTypeVisibility(ctx, (GraphicObjectTypes)i, (i == textureType));

	return true;
}


MessageLoadPolys::MessageLoadPolys(size_t numPolys)
{
	polygons.reserve(numPolys);
}

MessageLoadPolys::~MessageLoadPolys()
{
	for ( int i=0; i < polygons.size(); ++i )
		delete polygons[i];

	polygons.clear();
}

void MessageLoadPolys::addPoly(QueuePolygon* newPolygon)
{
	polygons.push_back(newPolygon);
}

bool MessageLoadPolys::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	VolumeInfo* info = ctx.renderer->getVolumeInfo();
	if ( !info )
		return false;

	for ( int i=0; i < polygons.size(); ++i )
	{
		QueuePolygon* poly = polygons[i];

		int index = poly->getIndex();
		int frame = poly->getFrame();

		if ( frame < 0 )
		{
			char buff[128];
			snprintf(buff, sizeof(buff), "Cannot add a polygon to a negative frame! Polygon:%d, Frame:%d", index, frame);
			sendErrMessage(ctx, buff);

			return false;
		}

		GraphicObjectNode* oldNode = ctx.renderer->findSceneObject(GraphicObjectTypes::Polygons, index);
		if ( oldNode )
		{
			char buff[128];
			snprintf(buff, sizeof(buff), "Polygon index already exists! Polygon:%d", index);
			sendErrMessage(ctx, buff);

			return false;
		}

		// Per-frame polygon parents live on the viewer context (one set per viewer)
		std::vector<SceneNode*>& rootNodes = ctx.polygonRootNodes;
		if ( rootNodes.empty() )
		{
			rootNodes.resize(ctx.renderer->getNumberOfFrames());
			for ( int i = 0; i < ctx.renderer->getNumberOfFrames(); ++i )
				rootNodes[i] = NULL;
		}

		if ( frame >= ctx.renderer->getNumberOfFrames() )
		{
			char buff[128];
			snprintf(buff, sizeof(buff), "Polygon frame: %d is greater than movie frames: %d!", frame, ctx.renderer->getNumberOfFrames());
			sendErrMessage(ctx, buff);

			return false;
		}

		SceneNode* frameNode = rootNodes[frame];
		if ( frameNode == NULL )
		{
			frameNode = new SceneNode(GraphicObjectTypes::Group);
			ctx.renderer->attachToRootScene(frameNode, Renderer::Section::Main, frame);
			rootNodes[frame] = frameNode;
		}

		double* color = poly->getcolorData();
		Color polyColor(color[0], color[1], color[2], 1.0f);

		// TODO: Can we build this into the local to parent without screwing up normals?
		info->imageToModelSpace(poly->getvertData(), poly->getNumVerts());

		std::shared_ptr<MeshPrimitive> polyMesh = createPolygonMesh(ctx, poly->getfaceData(), poly->getNumFaces(), poly->getvertData(), poly->getNumVerts(), poly->getnormData(), poly->getNumNormals(), polyColor);
		std::shared_ptr<PolygonMaterial> polyMat = std::make_shared<PolygonMaterial>(ctx.renderer.get());

		GraphicObjectNode* polyNode = new GraphicObjectNode(index, GraphicObjectTypes::Polygons, polyMesh, polyMat);
		polyNode->setLabel(poly->getLabel());
		polyNode->setWireframe(true);

		polyNode->attachToParentNode(frameNode);
	}

	return true;
}



bool MessageDeletePoly::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return true;

	GraphicObjectNode* removeNode = ctx.renderer->findSceneObject(GraphicObjectTypes::Polygons, index);
	if ( !removeNode )
		return true;

	removeNode->detatchFromParentNode();
	delete removeNode;

	return true;
}



bool MessageDeleteAllPolys::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return true;

	ctx.renderer->removeSceneObjects(GraphicObjectTypes::Polygons);
	ctx.polygonRootNodes.clear();

	return true;
}
