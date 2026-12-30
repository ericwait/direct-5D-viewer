#include "Global/ViewerContext.h"
#include "Global/Defines.h"
#include "D3d/Camera.h"
#include "D3d/SceneNode.h"
#include "Global/Vec.h"
#include "D3d/VolumeInfo.h"
#include "Messages/QueuePolygon.h"
#include "Messages/MessageQueue.h"

#include <Windows.h>

#include <set>
#include <vector>
#include <memory>

using std::vector;

std::shared_ptr<MeshPrimitive> createPolygonMesh(ViewerContext& ctx, double* faceData, size_t numFaces, double* vertData, size_t numVerts, double* normData, size_t numNormals, const Color& color)
{
	std::vector<Vec<unsigned int>> faces;
	std::vector<Vec<float>> verts;
	std::vector<Vec<float>> normals;

	faces.resize(numFaces);
	verts.resize(numVerts);
	normals.resize(numNormals);

	for (int i = 0; i < numFaces; ++i)
	{
		Vec<unsigned int>& curFace = faces[i];

		curFace.x = unsigned int(faceData[i]);
		curFace.y = unsigned int(faceData[i + numFaces]);
		curFace.z = unsigned int(faceData[i + 2 * numFaces]);

		curFace = curFace - 1;
	}

	for (int i = 0; i < numVerts; ++i)
	{
		Vec<float>& curVert = verts[i];

		curVert.x = float(vertData[i]);
		curVert.y = float(vertData[i + numVerts]);
		curVert.z = float(vertData[i + 2 * numVerts]);

		Vec<float>& curNormal = normals[i];

		curNormal.x = float(normData[i]);
		curNormal.y = float(normData[i + numVerts]);
		curNormal.z = float(normData[i + 2 * numVerts]);
	}

	return std::make_shared<StaticColorMesh>(ctx.renderer.get(), faces, verts, normals, color);
}


HRESULT createBorder(ViewerContext& ctx, Vec<float> scale)
{
	if ( !ctx.renderer )
		return E_FAIL;

	std::vector<Vec<float>> vertices;
	std::vector<Vec<unsigned int>> faces;
	std::vector<Vec<float>> normals;

	faces.resize(12);
	vertices.resize(24);
	normals.resize(24);

	for (int i = 0; i < 6; ++i)
	{
		faces[2 * i] = MeshPrimitive::unitQuadIdx[0] + 4 * i;
		faces[2 * i + 1] = MeshPrimitive::unitQuadIdx[1] + 4 * i;
	}

	Eigen::Affine3f placeTfm(Eigen::Translation3f(0.0f, 0.0f, -0.5f));
	Eigen::Affine3f rotXTfm(Eigen::AngleAxisf(M_PI / 2.0f, Eigen::Vector3f::UnitX()));
	Eigen::Affine3f scaleTfm(Eigen::Scaling(scale.y, scale.x, scale.z) * 2.0f);

	// Use rotation about x-axis to get plane vertices for 4 sides of the cube
	Eigen::Affine3f orientTfm = Eigen::Affine3f::Identity();
	for (int i = 0; i < 16; ++i)
	{
		Eigen::Vector4f vert(MeshPrimitive::unitQuadVerts[i % 4].x, MeshPrimitive::unitQuadVerts[i % 4].y, MeshPrimitive::unitQuadVerts[i % 4].z, 1.0f);

		vert = scaleTfm * orientTfm * placeTfm * vert;
		vertices[i] = Vec<float>(vert[0], vert[1], vert[2]);

		if ( i % 4 == 3 )
			orientTfm = rotXTfm * orientTfm;
	}

	// Positive rotation about y-axis for the 5th side
	orientTfm = Eigen::AngleAxisf(M_PI / 2.0f, Eigen::Vector3f::UnitY());
	for (int i = 16; i < 20; ++i)
	{
		Eigen::Vector4f vert(MeshPrimitive::unitQuadVerts[i % 4].x, MeshPrimitive::unitQuadVerts[i % 4].y, MeshPrimitive::unitQuadVerts[i % 4].z, 1.0f);

		vert = scaleTfm * orientTfm * placeTfm * vert;
		vertices[i] = Vec<float>(vert[0], vert[1], vert[2]);
	}


	// Negative rotation about y-axis for the 5th side
	orientTfm = Eigen::AngleAxisf(-M_PI / 2.0f, Eigen::Vector3f::UnitY());
	for (int i = 20; i < 24; ++i)
	{
		Eigen::Vector4f vert(MeshPrimitive::unitQuadVerts[i % 4].x, MeshPrimitive::unitQuadVerts[i % 4].y, MeshPrimitive::unitQuadVerts[i % 4].z, 1.0f);

		vert = scaleTfm * orientTfm * placeTfm * vert;
		vertices[i] = Vec<float>(vert[0], vert[1], vert[2]);
	}

	for (int i = 0; i < 6; ++i)
	{
		Vec<float> edge1, edge2;

		edge1 = vertices[faces[2 * i].e[1]] - vertices[faces[2 * i].e[0]];
		edge2 = vertices[faces[2 * i].e[2]] - vertices[faces[2 * i].e[0]];

		Vec<float> triDir = Vec<float>::cross(edge1,edge2);
		for (int j = 0; j < 4; ++j)
			normals[faces[2 * i].e[0] + j] = triDir.normal();
	}

	std::shared_ptr<MeshPrimitive> borderMesh = std::make_shared<StaticColorMesh>(ctx.renderer.get(), faces, vertices, normals, Color(0.0f,0.0f,0.0f,1.0f));
	std::shared_ptr<PolygonMaterial> borderMat = std::make_shared<PolygonMaterial>(ctx.renderer.get());
	GraphicObjectNode* borderNode = new GraphicObjectNode(0, GraphicObjectTypes::Border, borderMesh, borderMat);
	
	borderNode->setLightOn(false);
	ctx.renderer->attachToRootScene(borderNode, Renderer::Pre, 0);

	return S_OK;
}

void clearAllTextures(ViewerContext& ctx, GraphicObjectTypes type)
{
	if ( !ctx.renderer )
		return;

	ctx.renderer->removeSceneObjects(type);
}

HRESULT initVolume(ViewerContext& ctx, int numFrames, int numChannels, Vec<size_t> dims, Vec<float> physicalSize, bool columnMajor)
{
	if ( !ctx.renderer )
		return E_FAIL;

	// Setup volume information
	ctx.renderer->initVolumeInfo(numFrames, numChannels, dims, physicalSize, columnMajor);

	// Delete old border volumes if they exist
	ctx.renderer->removeSceneObjects(GraphicObjectTypes::Border);

	HRESULT hr = createBorder(ctx, physicalSize/physicalSize.maxValue());
	if ( FAILED(hr) )
		return hr;

	// Clear out old texture graphic object nodes
	for ( int i=GraphicObjectTypes::OriginalVolume; i < GraphicObjectTypes::NumGO; ++i )
		clearAllTextures(ctx, (GraphicObjectTypes)i);

	return S_OK;
}

void clearTextureFrame(ViewerContext& ctx, int frame, GraphicObjectTypes typ)
{
	if ( !ctx.renderer )
		return;

	GraphicObjectNode* node = ctx.renderer->findSceneObject(typ, frame);
	if ( node )
		delete node;
}

HRESULT loadTextureFrame(ViewerContext& ctx, GraphicObjectTypes typ, int frame, unsigned char* image)
{
	if ( !ctx.renderer )
		return E_FAIL;

	clearTextureFrame(ctx, frame, typ);

	const VolumeInfo* info = ctx.renderer->getVolumeInfo();
	if ( info == NULL )
		return S_FALSE;

	GraphicObjectNode* volumeNode = info->createNode(typ, frame, image);

	ctx.renderer->attachToRootScene(volumeNode, Renderer::Section::Main, frame);

	return S_OK;
}

HRESULT loadVolumeTexture(ViewerContext& ctx, unsigned char* image, GraphicObjectTypes typ)
{
	if ( !ctx.renderer )
		return E_FAIL;

	clearAllTextures(ctx, typ);

	const VolumeInfo* info = ctx.renderer->getVolumeInfo();

	int numFrames = info->getFrames();
	int numChannels = info->getChannels();
	Vec<size_t> dims = info->getDims();

	for (int i = 0; i < numFrames; ++i)
	{
		const unsigned char* imFrame = image + i*numChannels*dims.product();
		GraphicObjectNode* volumeNode = info->createNode(typ, i, imFrame);

		ctx.renderer->attachToRootScene(volumeNode, Renderer::Section::Main, i);
	}

	return S_OK;
}

void attachWidget(ViewerContext& ctx, double* arrowFaces, size_t numArrowFaces, double* arrowVerts, size_t numArrowVerts, double* arrowNorms, size_t numArrowNorms,
	double* sphereFaces, size_t numSphereFaces, double* sphereVerts, size_t numSphereVerts, double* sphereNorms, size_t numSphereNorms)
{
	if ( !ctx.renderer )
		return;

	SceneNode* widgetScene = new SceneNode(GraphicObjectTypes::Group);
	ctx.renderer->attachToRootScene(widgetScene, Renderer::Section::Post, 0);

	std::shared_ptr<MeshPrimitive> arrowMeshX = createPolygonMesh(ctx, arrowFaces, numArrowFaces, arrowVerts, numArrowVerts, arrowNorms, numArrowNorms, Color(1.0f, 0.2f, 0.2f, 1.0f));
	std::shared_ptr<MeshPrimitive> arrowMeshY = createPolygonMesh(ctx, arrowFaces, numArrowFaces, arrowVerts, numArrowVerts, arrowNorms, numArrowNorms, Color(0.1f, 1.0f, 0.1f, 1.0f));
	std::shared_ptr<MeshPrimitive> arrowMeshZ = createPolygonMesh(ctx, arrowFaces, numArrowFaces, arrowVerts, numArrowVerts, arrowNorms, numArrowNorms, Color(0.4f, 0.4f, 1.0f, 1.0f));
	std::shared_ptr<MeshPrimitive> sphereMesh = createPolygonMesh(ctx, sphereFaces, numSphereFaces, sphereVerts, numSphereVerts, sphereNorms, numSphereNorms, Color(0.9f, 0.9f, 0.9f, 1.0f));

	std::shared_ptr<PolygonMaterial> arrowMat = std::make_shared<PolygonMaterial>(ctx.renderer.get());

	GraphicObjectNode* arrowXnode = new GraphicObjectNode(0, GraphicObjectTypes::Widget, arrowMeshX, arrowMat);
	arrowXnode->setLocalToParent(DirectX::XMMatrixRotationY(DirectX::XM_PI / 2.0f));
	arrowXnode->attachToParentNode(widgetScene);

	GraphicObjectNode* arrowYnode = new GraphicObjectNode(1, GraphicObjectTypes::Widget, arrowMeshY, arrowMat);
	arrowYnode->setLocalToParent(DirectX::XMMatrixRotationX(-DirectX::XM_PI / 2.0f));
	arrowYnode->attachToParentNode(widgetScene);

	GraphicObjectNode* arrowZnode = new GraphicObjectNode(2, GraphicObjectTypes::Widget, arrowMeshZ, arrowMat);
	arrowZnode->attachToParentNode(widgetScene);

	GraphicObjectNode* sphereNode = new GraphicObjectNode(3, GraphicObjectTypes::Widget, sphereMesh, arrowMat);
	sphereNode->attachToParentNode(widgetScene);
}

