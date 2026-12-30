#pragma once
#include "D3d/SceneNode.h"
#include "D3d/MeshPrimitive.h"

#include <vector>
#include <set>

class ViewerContext;

std::shared_ptr<MeshPrimitive> createPolygonMesh(ViewerContext& ctx, double* faceData, size_t numFaces, double* vertData, size_t numVerts, double* normData, size_t numNormals, const Color& color);

void clearTextureFrame(ViewerContext& ctx, int frame, GraphicObjectTypes typ);
void clearAllTextures(ViewerContext& ctx, GraphicObjectTypes type);

// These return true on success and false on failure (no renderer, or no volume
// has been initialized yet for the texture loaders).
bool createBorder(ViewerContext& ctx, Vec<float> scale);
bool initVolume(ViewerContext& ctx, int numFrames, int numChannels, Vec<size_t> dims, Vec<float> physicalSize, bool columnMajor);
bool loadTextureFrame(ViewerContext& ctx, GraphicObjectTypes typ, int frame, unsigned char* image);
bool loadVolumeTexture(ViewerContext& ctx, unsigned char* image, GraphicObjectTypes typ);

void attachWidget(ViewerContext& ctx, double* arrowFaces, size_t numArrowFaces, double* arrowVerts, size_t numArrowVerts, double* arrowNorms, size_t numArrowNorms,
	double* sphereFaces, size_t numSphereFaces, double* sphereVerts, size_t numSphereVerts, double* sphereNorms, size_t numSphereNorms);

