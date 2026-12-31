////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#pragma once
#include "D3d/VertexLayouts.h"
#include "D3d/Renderer.h"

#include "Global/Vec.h"
#include "Global/Color.h"

#include "Rhi/GpuTypes.h"

#include <cstdint>
#include <vector>
#include <string>

class MeshPrimitive
{
	friend class Renderer;
	friend class GraphicObjectNode;

public:
	static const Vec<uint32_t> unitQuadIdx[2];
	static const Vec<float> unitQuadVerts[4];
	static const Vec<float> unitQuadNorms[4];

	virtual Color getColor(){return Color(1.0f,1.0f,1.0f,1.0f);};

	bool checkIntersect(Vec<float> lclPntVec, Vec<float> lclDirVec, float& depthOut);

	~MeshPrimitive();
protected:
	MeshPrimitive(Renderer* rendererIn, VertexLayout::Types layoutType = VertexLayout::Types::P,
		const std::string& shaderFile = "DefaultMeshShaders", const std::string& shaderFunc = "DefaultMeshVertexShader");

	MeshPrimitive(Renderer* rendererIn,
		const std::vector<Vec<uint32_t>>& faces, const std::vector<Vec<float>>& vertices,
		const std::vector<Vec<float>>& normals = std::vector<Vec<float>>(),
		const std::vector<Vec<float>>& textureUV = std::vector<Vec<float>>(),
		const std::vector<Color>& colors = std::vector<Color>());	

	void setupMesh(const std::vector<Vec<uint32_t>>& facesIn, const std::vector<Vec<float>>& verticesIn,
		const std::vector<Vec<float>>& normalsIn = std::vector<Vec<float>>(),
		const std::vector<Vec<float>>& texUVsIn = std::vector<Vec<float>>(),
		const std::vector<Color>& colorsIn = std::vector<Color>());

	void cleanupMesh();

	void loadShader(const std::string& shaderFile, const std::string& shaderFunc);
	// dynamicVerts creates a vertex buffer that can be rewritten every frame
	void initializeResources(bool dynamicVerts = false);
	void updateCenterOfMass();

	Vec<float> getCenterOfMass() const {return centerOfMass;}
	bool intersectTriangle(Vec<uint32_t> face, Vec<float> lclPntVec, Vec<float> lclDirVec, Vec<float>& triCoord);

	// TODO: This really should probably be part of the material system
	// Overloaded to change the way transforms get passed to the vertex shader
	virtual Eigen::Matrix4f computeLocalToWorld(const Eigen::Matrix4f& parentToWorld){return parentToWorld;}

	// Default construction leaves every resource handle empty so a mesh can exist
	// (and be destroyed) without a renderer, e.g. for headless geometry tests.
	MeshPrimitive()
		: renderer(NULL), numFaces(0), numVerts(0), vertShaderIdx(-1),
		layout(VertexLayout::Types::P)
	{}


	Renderer* renderer;

	size_t numFaces;
	size_t numVerts;
	Vec<float> centerOfMass;

	// Triangle resources
	std::vector<Vec<uint32_t>> faces;
	std::vector<Vec<float>> vertices;
	std::vector<Vec<float>> normals;
	std::vector<Vec<float>> texUVs;
	std::vector<Color> colors;
	std::vector<Color> backColors;

	// Render resources
	int vertShaderIdx;

	VertexLayout layout;

	GpuBufferHandle vertexBuffer;
	GpuBufferHandle indexBuffer;
};


class StaticColorMesh : public MeshPrimitive
{
	virtual Color getColor();

public:
	StaticColorMesh(Renderer* renderer, const std::vector<Vec<uint32_t>>& faces, const std::vector<Vec<float>>& vertices,
		const std::vector<Vec<float>>& normals, const Color& color);

	StaticColorMesh(Renderer* renderer, const std::vector<Vec<uint32_t>>& faces, const std::vector<Vec<float>>& vertices,
		const std::vector<Vec<float>>& normals, const std::vector<Color>& colors);
};


class TextQuads : public MeshPrimitive
{
public:
	TextQuads(Renderer* renderer, size_t maxQuads);

	void clearQuads();
	bool addQuad(const Vec<float> pos[4], const Vec<float> uv[4], const Color& color, const Color& backColor);

	void updateResources();

private:
	// CPU staging copy of the interleaved vertices, uploaded by updateResources()
	std::vector<uint8_t> stagedVerts;

	int maxQuads;
	int maxFaces;
};


class ViewAlignedPlanes : public MeshPrimitive
{
public:
	ViewAlignedPlanes(Renderer* renderer, Vec<size_t> volDims, Vec<float> scaleDims);

protected:
	virtual Eigen::Matrix4f computeLocalToWorld(const Eigen::Matrix4f& parentToWorld);

private:
	void buildViewAlignedPlanes(Vec<size_t> volDims, std::vector<Vec<uint32_t>>& faces,
		std::vector<Vec<float>>& vertices, std::vector<Vec<float>>& textureUV);

	// Need to keep these around for transforms
	// TODO: Put all shader refs together into the material?
	Vec<size_t> dims;

	// This is the size of the texture in physical space
	Vec<float> physicalSize;
};
