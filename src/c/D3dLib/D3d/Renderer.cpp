////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#include "D3d/Renderer.h"
#include "D3d/MeshPrimitive.h"
#include "D3d/Material.h"
#include "D3d/MaterialParams.h"
#include "D3d/Camera.h"
#include "D3d/EigenHelpers.h"
#include "D3d/Timer.h"
#include "D3d/RenderTarget.h"
#include "D3d/DepthTarget.h"
#include "D3d/VolumeInfo.h"
#include "D3d/TextRenderer.h"

#include "Global/Defines.h"
#include "Global/ViewerContext.h"
#include "D3d/SceneNode.h"

#include "Global/ErrorMsg.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <set>
#include <map>
#include <regex>
#include <string>
#include <fstream>
#include <system_error>

const std::string SHADER_DIR = "Shaders";
const float Renderer::cornerVolumeDist = 1.75f;

namespace
{
	// A monospace TrueType font that ships with the operating system. When the
	// file is missing the text atlas falls back to its built-in bitmap font, so
	// this never has to succeed.
	std::string defaultFontPath()
	{
#if defined(_WIN32)
		return "C:/Windows/Fonts/consola.ttf";
#elif defined(__APPLE__)
		const char* const candidates[] = {
			"/System/Library/Fonts/Menlo.ttc",
			"/System/Library/Fonts/Monaco.ttf",
			"/System/Library/Fonts/Supplemental/Courier New.ttf"};

		for ( const char* candidate : candidates )
		{
			std::error_code ec;
			if ( std::filesystem::exists(candidate, ec) )
				return candidate;
		}

		return candidates[0];
#else
		return "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf";
#endif
	}
}

Renderer::Renderer(ViewerContext* ctx, std::unique_ptr<IGpuDevice> device)
	: gpuDevice(std::move(device)), deviceReady(false), context(ctx)
{
	rootScene = NULL;
	textRenderer = NULL;
	volInfo = NULL;
	lastChain = TargetChains::Screen;

	isDirty = true;
	isRendering = false;
	backgroundColor = Vec<float>(0.25f, 0.25f, 0.25f);
	currentFrame = 0;
	clipChunkPercent = 1.0f;
	FrontClipPos(-cornerVolumeDist);
	BackClipPos(cornerVolumeDist);
	numPlanes = 0;
	labelsOn = true;
	frameNumOn = true;
	scaleTextOn = true;
	scaleBarOn = true;
	fpsOn = false;
	statsOn = false;
	captureFilePath = "./";
	captureFileName = "";
	dllRoot = "";

	for(int i = 0; i<NUM_TIMES; ++i)
	{
		frameTimes[i] = 0;
		startTimes[i] = 0;
		preTimes  [i] = 0;
		mainTimes [i] = 0;
		postTimes [i] = 0;
		gdiTimes  [i] = 0;
		endTimes  [i] = 0;
	}

	curTimeIdx = 0;
}

Renderer::~Renderer()
{
	SAFE_DELETE(volInfo);
	SAFE_DELETE(rootScene);
	SAFE_DELETE(textRenderer);

	clearVertexShaderList();
	clearPixelShaderList();

	clearFallbackShaders();

	destroyBuffer(vertexShaderConstBuffer);
	vertexShaderConstBuffer = GpuBufferHandle();

	releaseDepthStencils();
	releaseRenderTargets();

	// Every GPU handle is gone by now; the device (and the pipeline states it
	// caches) goes last.
	releaseDevice();
}

long Renderer::init(std::string rootDir, Vec<int> viewportSizeIn, void* nativeWindowHandle)
{
	dllRoot = rootDir;

	// Default scaling is 100% except
	for (int i = 0; i < TargetChains::NumTC; ++i)
		dpiScale[i] = 100;
	// Main backbuffer scale is 150% to improve render speed
	dpiScale[TargetChains::Screen] = 100;

	for (int i = 0; i < TargetChains::NumTC; ++i)
		setViewportSize(viewportSizeIn, (TargetChains)i);

	if ( !initDevice() )
		return -1;

	initRenderTargets(nativeWindowHandle);
	initDepthStencils();

	vertexShaderConstBuffer = createConstantBuffer(sizeof(VertexShaderConstBuffer));
	if ( !vertexShaderConstBuffer )
	{
		sendErrMessage(context, "Unable to create the vertex shader constant buffer!");
		return -1;
	}

	rootScene = new RootSceneNode(context);

	resetRootWorldTransform();

	initFallbackShaders();

	resetViewPort(TargetChains::Screen);

	// Make sure this is initialized after fallback renderers and viewports
	textRenderer = new TextRenderer(this, defaultFontPath(), 20);

	setRendering(true);

	return 0;
}

bool Renderer::initDevice()
{
	if ( deviceReady )
		return true;

	// Nothing was injected: use the platform's own backend
	if ( !gpuDevice )
		gpuDevice = createDefaultGpuDevice();

	if ( !gpuDevice )
	{
		sendErrMessage(context, "No GPU device is available on this platform!");
		return false;
	}

	// The device comes up with alpha blending enabled
	std::string deviceError;
	if ( !gpuDevice->initialize(deviceError) )
	{
		sendErrMessage(context, "Unable to initialize the GPU device: " + deviceError);
		return false;
	}

	deviceReady = true;
	return true;
}

std::string Renderer::getBackendName() const
{
	return gpuDevice ? std::string(gpuDevice->backendName()) : std::string();
}

std::string Renderer::getShaderPath(const std::string& shaderName) const
{
	const std::string extension = gpuDevice ? std::string(gpuDevice->shaderExtension()) : std::string(".hlsl");

	return dllRoot + "/" + SHADER_DIR + "/" + shaderName + extension;
}

void Renderer::releaseDevice()
{
	if ( gpuDevice && deviceReady )
		flushContext();

	deviceReady = false;
	gpuDevice.reset();
}

void Renderer::initRenderTargets(void* nativeWindowHandle)
{
	Vec<int> size = getViewportSize(TargetChains::Screen);
	renderChains[TargetChains::Screen][RenderTargetTypes::DefaultRT] = std::make_shared<SwapChainTarget>(this, nativeWindowHandle, size.x, size.y);
	renderChains[TargetChains::Capture][RenderTargetTypes::DefaultRT] = std::make_shared<ReadbackRenderTarget>(this, size.x, size.y);
}

void Renderer::releaseRenderTargets()
{
	// Assign null (these are shared pointers, so it'll clear the render targets)
	for ( int i=0; i < TargetChains::NumTC; ++i )
	{
		for ( int j=0; j < RenderTargetTypes::NumRT; ++j )
			renderChains[i][j] = nullptr;
	}
}

void Renderer::initDepthStencils()
{
	Vec<int> size = viewportSize[TargetChains::Screen];
	depthChains[TargetChains::Screen][DepthTargetTypes::DefaultDT] = std::make_shared<RenderDepthTarget>(this, size.x, size.y);
	depthChains[TargetChains::Capture][DepthTargetTypes::DefaultDT] = std::make_shared<RenderDepthTarget>(this, size.x, size.y);
}

void Renderer::releaseDepthStencils()
{
	// Assign null (these are shared pointers, so it'll clear the depth targets)
	for ( int i=0; i < TargetChains::NumTC; ++i )
	{
		for ( int j=0; j < DepthTargetTypes::NumDT; ++j )
			depthChains[i][j] = nullptr;
	}
}

GpuBufferHandle Renderer::createVertexBuffer(GpuBufferAccess access, size_t bufferSize, const void* initData)
{
	if ( !gpuDevice || bufferSize == 0 )
		return GpuBufferHandle();

	return gpuDevice->createBuffer(GpuBufferUsage::Vertex, access, bufferSize, initData);
}

GpuBufferHandle Renderer::createIndexBuffer(GpuBufferAccess access, const std::vector<Vec<unsigned int>>& faces)
{
	if ( !gpuDevice || faces.size() == 0 )
		return GpuBufferHandle();

	// Three 32-bit indices per face
	return gpuDevice->createBuffer(GpuBufferUsage::Index, access, sizeof(Vec<unsigned int>) * faces.size(), faces.data());
}

GpuBufferHandle Renderer::createConstantBuffer(size_t size)
{
	if ( !gpuDevice || size == 0 )
		return GpuBufferHandle();

	return gpuDevice->createBuffer(GpuBufferUsage::Constant, GpuBufferAccess::Default, size, NULL);
}

bool Renderer::updateDynamicBuffer(GpuBufferHandle buffer, const void* data, size_t size)
{
	if ( !gpuDevice )
		return false;

	return gpuDevice->updateDynamicBuffer(buffer, data, size);
}

void Renderer::destroyBuffer(GpuBufferHandle buffer)
{
	if ( gpuDevice && buffer )
		gpuDevice->destroyBuffer(buffer);
}

void Renderer::updateShaderParams(const void* params, size_t size, GpuBufferHandle buffer)
{
	gpuDevice->updateBuffer(buffer, params, size);
}

void Renderer::togglestats()
{
	statsOn = !statsOn;
	if(!fpsOn)
		fpsOn = true;
}

std::string makeVariableString(const std::map<std::string, std::string>& variables)
{
	std::string strOut;
	for (auto varIter=variables.begin(); varIter != variables.end(); ++varIter)
	{
		strOut += varIter->first + "=" + varIter->second + ",";
	}

	return strOut;
}

// Last write time of a file, or the earliest representable time if it is missing
// or unreadable (so such a file never looks newer than a registered shader).
static std::filesystem::file_time_type getFileUpdateTime(const std::string& filePath)
{
	std::error_code ec;
	const std::filesystem::file_time_type lastUpdate = std::filesystem::last_write_time(std::filesystem::path(filePath), ec);
	if ( ec )
		return (std::filesystem::file_time_type::min)();

	return lastUpdate;
}

int Renderer::registerVertexShader(const std::string& filename, const std::string& entrypoint,
		VertexLayout layoutInfo, const std::map<std::string, std::string>& variables)
{
	std::string paramStr = makeVariableString(variables);

	std::string shaderLookupName = filename + ":" + entrypoint + "_" + layoutInfo.getName() + ":" + paramStr;
	if ( 0 != vertexShaderMap.count(shaderLookupName) )
	{
		return vertexShaderMap[shaderLookupName];
	}

	std::string shaderPath = getShaderPath(filename);

	// Add a new shader entry regardless of error state (build error entry by default)
	int entryIdx = (int)vertexShaderRegistry.size();

	VertexShaderEntry newEntry;
	newEntry.filename = filename;
	newEntry.entryFunc = entrypoint;
	newEntry.vars = variables;
	newEntry.update = getFileUpdateTime(shaderPath);
	newEntry.layoutInfo = layoutInfo;

	// Assume an error case
	newEntry.error = true;
	newEntry.shader = fallbackVSs[layoutInfo.getType()];

	vertexShaderRegistry.push_back(newEntry);
	vertexShaderMap.insert(std::pair<std::string,int>(shaderLookupName,entryIdx));

	GpuVertexShaderHandle newShader = compileVertexShader(shaderPath, entrypoint, variables, layoutInfo.getLayoutDesc());
	if ( !newShader )
	{
		return entryIdx;
	}

	vertexShaderRegistry[entryIdx].error = false;
	vertexShaderRegistry[entryIdx].shader = newShader;

	return entryIdx;
}

int Renderer::registerPixelShader(const std::string& filename, const std::string& entrypoint, const std::map<std::string, std::string>& variables)
{
	std::string paramStr = makeVariableString(variables);

	std::string shaderLookupName = filename + ":" + entrypoint + ":" + paramStr;
	if ( 0 != pixelShaderMap.count(shaderLookupName) )
	{
		return pixelShaderMap[shaderLookupName];
	}

	std::string shaderPath = getShaderPath(filename);

	// Add a new shader entry regardless of error state (build error entry by default)
	int entryIdx = (int)pixelShaderRegistry.size();

	PixelShaderEntry newEntry;
	newEntry.filename = filename;
	newEntry.entryFunc = entrypoint;
	newEntry.vars = variables;
	newEntry.error = true;
	newEntry.update = getFileUpdateTime(shaderPath);

	// Assume an error case
	newEntry.error = true;
	newEntry.shader = fallbackPS;

	pixelShaderRegistry.push_back(newEntry);
	pixelShaderMap.insert(std::pair<std::string,int>(shaderLookupName,entryIdx));

	GpuPixelShaderHandle newShader = compilePixelShader(shaderPath, entrypoint, variables);
	if ( !newShader )
	{
		return entryIdx;
	}

	pixelShaderRegistry[entryIdx].error = false;
	pixelShaderRegistry[entryIdx].shader = newShader;

	return entryIdx;
}

void Renderer::initFallbackShaders()
{
	if ( !vertexShaderRegistry.empty() )
		clearVertexShaderList();

	if ( !pixelShaderRegistry.empty() )
		clearPixelShaderList();


	std::map<std::string, std::string> emptyVar;

	std::string vertexFuncPrefix = "FallbackVS";
	std::string shaderPath = getShaderPath("Fallback");

	for ( const auto& it : VertexLayout::layoutInfo )
	{
		std::string vertexFunc = vertexFuncPrefix + "_" + it.second.name;

		const std::vector<GpuVertexAttribute>& layoutDesc = it.second.inputLayout;

		GpuVertexShaderHandle newVertShader = compileVertexShader(shaderPath, vertexFunc, emptyVar, layoutDesc);
		if ( !newVertShader )
		{
			throw std::runtime_error("Unable to create default fallback vertex shader!");
		}

		// Replaces (and releases) a fallback left over from an earlier call
		GpuVertexShaderHandle& fallbackVS = fallbackVSs[it.first];
		if ( fallbackVS )
			gpuDevice->destroyVertexShader(fallbackVS);

		fallbackVS = newVertShader;
	}
	
	std::string pixelFunc = "FallbackPS";

	GpuPixelShaderHandle newPixelShader = compilePixelShader(shaderPath, pixelFunc, emptyVar);
	if ( !newPixelShader )
	{
		throw std::runtime_error("Unable to create default fallback pixel shader!");
	}

	if ( fallbackPS )
		gpuDevice->destroyPixelShader(fallbackPS);

	fallbackPS = newPixelShader;
}

int Renderer::updateRegisteredShaders()
{
	int updatedShaders = 0;

	// Check for updated file times in vertex shader files
	for ( int i = 0; i < vertexShaderRegistry.size(); ++i )
	{
		std::string shaderPath = getShaderPath(vertexShaderRegistry[i].filename);
		const std::filesystem::file_time_type updateTime = getFileUpdateTime(shaderPath);

		if ( vertexShaderRegistry[i].update >= updateTime )
			continue;

		updateVertexShader(i);
		vertexShaderRegistry[i].update = updateTime;

		updatedShaders = 1;
	}

	// Check for updated file times in pixel shader files
	for ( int i = 0; i < pixelShaderRegistry.size(); ++i )
	{
		std::string shaderPath = getShaderPath(pixelShaderRegistry[i].filename);
		const std::filesystem::file_time_type updateTime = getFileUpdateTime(shaderPath);

		if ( pixelShaderRegistry[i].update >= updateTime )
			continue;

		updatePixelShader(i);
		pixelShaderRegistry[i].update = updateTime;

		updatedShaders = 1;
	}

	return updatedShaders;
}

void Renderer::updateVertexShader(int entryIdx)
{
	VertexShaderEntry& vsEntry = vertexShaderRegistry[entryIdx];

	std::string shaderPath = getShaderPath(vsEntry.filename);

	bool error = vsEntry.error;

	// Clean out the old shader and layout entries
	if ( !error )
	{
		if ( boundVertexShader == vsEntry.shader )
			boundVertexShader = GpuVertexShaderHandle();
		gpuDevice->destroyVertexShader(vsEntry.shader);
	}

	// Set up shader entry for the error case
	vsEntry.error = true;
	vsEntry.shader = fallbackVSs[vsEntry.layoutInfo.getType()];

	GpuVertexShaderHandle newShader = compileVertexShader(shaderPath, vsEntry.entryFunc, vsEntry.vars, vsEntry.layoutInfo.getLayoutDesc());
	if ( !newShader )
	{
		return;
	}

	vsEntry.error = false;
	vsEntry.shader = newShader;
}

void Renderer::updatePixelShader(int entryIdx)
{
	PixelShaderEntry& psEntry = pixelShaderRegistry[entryIdx];

	std::string shaderPath = getShaderPath(psEntry.filename);

	bool error = psEntry.error;

	// Clean out the old shader and layout entries
	if ( !error )
	{
		if ( boundPixelShader == psEntry.shader )
			boundPixelShader = GpuPixelShaderHandle();
		gpuDevice->destroyPixelShader(psEntry.shader);
	}

	// Set up shader entry for the error case
	psEntry.error = true;
	psEntry.shader = fallbackPS;

	GpuPixelShaderHandle newShader = compilePixelShader(shaderPath, psEntry.entryFunc, psEntry.vars);
	if ( !newShader )
	{
		return;
	}

	psEntry.error = false;
	psEntry.shader = newShader;
}

void Renderer::clearVertexShaderList()
{
	for ( int i = 0; i<vertexShaderRegistry.size(); ++i )
	{
		// Don't delete fallbacks (handled separately)
		if ( vertexShaderRegistry[i].error )
			continue;

		gpuDevice->destroyVertexShader(vertexShaderRegistry[i].shader);
	}

	boundVertexShader = GpuVertexShaderHandle();
	vertexShaderRegistry.clear();
	vertexShaderMap.clear();
}

void Renderer::clearPixelShaderList()
{
	for ( int i = 0; i<pixelShaderRegistry.size(); ++i )
	{
		// Don't delete fallbacks (handled separately)
		if ( pixelShaderRegistry[i].error )
			continue;

		gpuDevice->destroyPixelShader(pixelShaderRegistry[i].shader);
	}

	boundPixelShader = GpuPixelShaderHandle();
	pixelShaderRegistry.clear();
	pixelShaderMap.clear();
}

void Renderer::clearFallbackShaders()
{
	for ( auto& it : fallbackVSs )
	{
		if ( it.second )
			gpuDevice->destroyVertexShader(it.second);
	}

	fallbackVSs.clear();

	if ( fallbackPS )
		gpuDevice->destroyPixelShader(fallbackPS);

	fallbackPS = GpuPixelShaderHandle();
}

float Renderer::FrontClipPos() const
{
	return frontClipPos;
}

void Renderer::FrontClipPos(float val)
{
	frontClipPos = val;
}

float Renderer::BackClipPos() const
{
	return backClipPos;
}

void Renderer::BackClipPos(float val)
{
	backClipPos = val;
}

void Renderer::renderUpdate()
{
	if ( needsUpdate() )
	{
		renderAll(TargetChains::Screen);

		isDirty = false;
	}
}

void Renderer::renderAll(TargetChains renderChain)
{
	uint64_t frameTime = GetTimeMs64();
	//rootScene->updateRenderableList();

	uint64_t startTime = GetTimeMs64();
	startRender(renderChain);
	startTimes[curTimeIdx] = GetTimeMs64()-startTime;

	uint64_t preTime = GetTimeMs64();
	renderBackground(renderChain);
	preTimes[curTimeIdx] = GetTimeMs64()-preTime;

	// Clear depth target before rendering polygons and volume data
	clearDepthTarget(renderChain, DepthTargetTypes::DefaultDT, 1.0f);

	uint64_t mainTime = GetTimeMs64();
	renderPolygons(renderChain);
	renderVolume(renderChain);
	mainTimes[curTimeIdx] = GetTimeMs64()-mainTime;

	// And again before rendering the widget
	clearDepthTarget(renderChain, DepthTargetTypes::DefaultDT, 1.0f);

	uint64_t postTime = GetTimeMs64();
	renderWidget(renderChain);
	postTimes[curTimeIdx] = GetTimeMs64()-postTime;

	uint64_t gdiTime = GetTimeMs64();
	renderTextOverlays(renderChain);
	gdiTimes[curTimeIdx] = GetTimeMs64()-gdiTime;

	uint64_t endTime = GetTimeMs64();
	endRender(renderChain);
	endTimes[curTimeIdx] = GetTimeMs64()-endTime;

	frameTimes[curTimeIdx] = GetTimeMs64()-frameTime;
	++curTimeIdx;
	if ( curTimeIdx >= NUM_TIMES )
		curTimeIdx = 0;
}

void Renderer::attachToRootScene(SceneNode* sceneIn, Section section,int frame)
{
	sceneIn->attachToParentNode(rootScene->getRenderSectionNode(section,frame));
}

void Renderer::removeSceneObjects(GraphicObjectTypes type)
{
	rootScene->removeRegisteredObjects(type);
}

GraphicObjectNode* Renderer::findSceneObject(GraphicObjectTypes type, int index)
{
	std::map<int, GraphicObjectNode*>& sceneObjects = rootScene->sceneObjectRegistry(type);

	if ( sceneObjects.count(index) == 0 )
		return NULL;

	return sceneObjects[index];
}

std::map<int, GraphicObjectNode*>& Renderer::allSceneObjects(GraphicObjectTypes type)
{
	return rootScene->sceneObjectRegistry(type);
}


void Renderer::attachTargets(TargetChains chain, RenderTargetTypes rt, DepthTargetTypes dt)
{
	GpuRenderTargetHandle renderTarget;
	GpuDepthTargetHandle depthTarget;
	if ( rt > RenderTargetTypes::NoneRT )
		renderTarget = renderChains[chain][rt]->getRenderTarget();

	if ( dt > DepthTargetTypes::NoneDT )
		depthTarget = depthChains[chain][dt]->getDepthTarget();

	gpuDevice->setRenderTargets(renderTarget, depthTarget);
}

void Renderer::detachTargets()
{
	gpuDevice->setRenderTargets(GpuRenderTargetHandle(), GpuDepthTargetHandle());
}

void Renderer::clearRenderTarget(TargetChains chain, RenderTargetTypes rt, Vec<float> clearColor)
{
	GpuRenderTargetHandle renderTarget = renderChains[chain][rt]->getRenderTarget();

	gpuDevice->clearRenderTarget(renderTarget, clearColor.x, clearColor.y, clearColor.z, 1.0f);
}

void Renderer::clearDepthTarget(TargetChains chain, DepthTargetTypes dt, float clearDepth)
{
	GpuDepthTargetHandle depthTarget = depthChains[chain][dt]->getDepthTarget();

	gpuDevice->clearDepthTarget(depthTarget, clearDepth);
}


void Renderer::renderBackground(TargetChains chain)
{
	const Camera* meshCamera = getMeshCamera();
	if ( !meshCamera )
		return;

	SceneNode* preRoot = rootScene->getRenderSectionNode(Renderer::Section::Pre, 0);
	if ( !preRoot )
		return;

	RenderFilter renderFilter(preRoot, GraphicObjectTypes::Border);

	GraphicObjectNode* node = renderFilter.first();
	for ( ; node != NULL; node = renderFilter.next() )
		renderNode(meshCamera, node);
}

void Renderer::renderPolygons(TargetChains chain)
{
	const Camera* meshCamera = getMeshCamera();
	if ( !meshCamera )
		return;

	SceneNode* mainRoot = rootScene->getRenderSectionNode(Renderer::Section::Main, currentFrame);
	if ( !mainRoot )
		return;

	RenderFilter renderFilter(mainRoot, GraphicObjectTypes::Polygons);

	GraphicObjectNode* node = renderFilter.first();
	for ( ; node != NULL; node = renderFilter.next() )
		renderNode(meshCamera, node, FrontClipPos(), BackClipPos());
}

void Renderer::renderVolume(TargetChains chain)
{
	const Camera* meshCamera = getMeshCamera();
	if ( !meshCamera )
		return;

	SceneNode* mainRoot = rootScene->getRenderSectionNode(Renderer::Section::Main, currentFrame);
	if ( !mainRoot )
		return;

	for ( int i = GraphicObjectTypes::OriginalVolume; i < GraphicObjectTypes::NumGO; ++i )
	{
		RenderFilter filt(mainRoot, (GraphicObjectTypes)i);
		for (GraphicObjectNode* node = filt.first() ; node != NULL; node = filt.next() )
			renderNode(meshCamera, node, FrontClipPos(), BackClipPos());
	}
}

void Renderer::renderWidget(TargetChains chain)
{
	const Camera* widgetCamera = getWidgetCamera();
	if ( !widgetCamera )
		return;

	SceneNode* postRoot = rootScene->getRenderSectionNode(Renderer::Section::Post, 0);
	if ( !postRoot )
		return;

	RenderFilter renderFilter(postRoot, GraphicObjectTypes::Widget);

	GraphicObjectNode* node = renderFilter.first();
	for ( ; node != NULL; node = renderFilter.next() )
		renderNode(widgetCamera, node);
}

void Renderer::renderTextOverlays(TargetChains chain)
{
	const Camera* meshCamera = getMeshCamera();

	if ( labelsOn && meshCamera )
	{
		SceneNode* mainRoot = rootScene->getRenderSectionNode(Renderer::Section::Main, currentFrame);
		if ( !mainRoot )
			return;

		RenderFilter renderFilter(mainRoot, GraphicObjectTypes::Polygons);

		GraphicObjectNode* node = renderFilter.first();
		for ( ; node != NULL; node = renderFilter.next() )
			renderLabel(chain, meshCamera, node);
	}

	if ( scaleBarOn && meshCamera )
		renderScaleValue(chain, meshCamera);

	if ( frameNumOn )
		renderFrameNum(chain);

	if ( fpsOn )
		renderFPS(chain);

	textRenderer->render();
}

void Renderer::startRender(TargetChains chain)
{
	if ( lastChain != chain )
		resetViewPort(chain);

	// Set up the camera projections
	if ( Camera* textCamera = getTextCamera() )
		textCamera->setViewportSize(getViewportSize(chain));
	if ( Camera* widgetCamera = getWidgetCamera() )
		widgetCamera->setViewportSize(getViewportSize(chain));
	if ( Camera* meshCamera = getMeshCamera() )
		meshCamera->setViewportSize(getViewportSize(chain));

	attachTargets(chain, RenderTargetTypes::DefaultRT, DepthTargetTypes::DefaultDT);

	clearRenderTarget(chain, RenderTargetTypes::DefaultRT, backgroundColor);
	clearDepthTarget(chain, DepthTargetTypes::DefaultDT, 1.0f);
}

void Renderer::endRender(TargetChains chain)
{
	if ( chain == TargetChains::Screen )
		getSwapChain()->present(0);

	detachTargets();
}

GpuVertexShaderHandle Renderer::compileVertexShader(const std::string& filename, const std::string& functionName,
	const std::map<std::string,std::string>& variables, const std::vector<GpuVertexAttribute>& layoutDesc)
{
	const std::string source = loadShaderSource(filename, variables);

	std::string errText;
	GpuVertexShaderHandle shader = gpuDevice->compileVertexShader(source, functionName, layoutDesc, errText);
	if ( !shader )
		reportShaderError(filename, errText);

	return shader;
}

GpuPixelShaderHandle Renderer::compilePixelShader(const std::string& filename, const std::string& functionName, const std::map<std::string, std::string>& variables)
{
	const std::string source = loadShaderSource(filename, variables);

	std::string errText;
	GpuPixelShaderHandle shader = gpuDevice->compilePixelShader(source, functionName, errText);
	if ( !shader )
		reportShaderError(filename, errText);

	return shader;
}

std::string Renderer::preprocessShader(const std::string& shader, const std::map<std::string, std::string>& repVars)
{
	std::string outShader = shader;

	// Match shader vars
	std::regex var_match("\\$(\\w+)");
	std::sregex_token_iterator regexMatcher(outShader.begin(), outShader.end(), var_match, 1);
	std::sregex_token_iterator doneMatch = std::sregex_token_iterator();

	std::set<std::string> shaderVars;
	for (std::sregex_token_iterator matches=regexMatcher; matches != doneMatch; ++matches)
	{
		std::string varName = matches->str();
		std::transform(varName.begin(), varName.end(), varName.begin(), ::toupper);

		shaderVars.insert(varName);
	}

	// Check for variable references missing definitions
	std::string missingDef;
	for (auto varIter = shaderVars.begin(); varIter != shaderVars.end(); ++varIter)
	{
		if (repVars.count(*varIter) > 0)
			continue;

		missingDef += *varIter + std::string(", ");
	}

	if (missingDef.size() > 0)
	{
		std::string err = std::string("Missing definition for ") + missingDef;
		sendErrMessage(context, err);

		return "";
	}

	// Replace each $ref with values
	for (auto varIter = shaderVars.begin(); varIter != shaderVars.end(); ++varIter)
	{
		std::string matchStr = std::string("(\\$") + *varIter + std::string(")");
		std::regex var_rep(matchStr, std::regex_constants::icase);

		outShader = std::regex_replace(outShader, var_rep, repVars.at(*varIter));
	}

	return outShader;
}

std::string Renderer::loadShaderSource(const std::string& filename, const std::map<std::string, std::string>& repVars)
{
	// Just use a file stream to read the whole shader at once
	std::ifstream shaderFile(filename);
	std::string shader((std::istreambuf_iterator<char>(shaderFile)), (std::istreambuf_iterator<char>()));

	// Replace any $vars that the material has passed down for this shader
	return preprocessShader(shader, repVars);
}

void Renderer::reportShaderError(const std::string& filename, const std::string& errText)
{
	const std::string errMsg = "Shader Compile Error: " + filename + ": " + errText;
	std::fprintf(stderr, "%s\n", errMsg.c_str());
	sendErrMessage(context, errMsg);
}

void Renderer::renderNode(const Camera* camera, const GraphicObjectNode* node, float frontClip, float backClip)
{
	const VertexShaderEntry& vsEntry = vertexShaderRegistry[node->mesh->vertShaderIdx];
	const PixelShaderEntry& psEntry = pixelShaderRegistry[node->material->shaderIdx];

	GpuVertexShaderHandle vertShader = vsEntry.shader;
	GpuPixelShaderHandle pixShader = psEntry.shader;

	// Don't try to use a good pixel-shader with a bad vertex shader
	if ( vsEntry.error )
		pixShader = fallbackPS;

	//Vertex Shader setup
	VertexShaderConstBuffer vcb;

	// Eigen stores column-major and the shaders compute mul(Pos, World), so the
	// transpose puts each row of the column-vector matrix where HLSL reads a column.
	vcb.projectionTransform = camera->getProjectionTransform().transpose();
	vcb.viewTransform       = camera->getViewTransform().transpose();
	vcb.worldTransform      = node->getLocalToWorld().transpose();
	vcb.depthPeelPlanes = Eigen::Vector4f(frontClip, backClip, 0.0f, 0.0f);
	updateShaderParams(&vcb, sizeof(vcb), vertexShaderConstBuffer);

	if ( boundVertexShader != vertShader )
	{
		setVertexShader(vertShader);
		boundVertexShader = vertShader;
	}

	setGeometry(node->mesh->layout, node->mesh->vertexBuffer, node->mesh->indexBuffer);


	// Material and pixel shader setup

	//Pixel Shader setup
	node->material->updateTransformParams(node->getLocalToWorldTransform(), camera->getViewTransform(), camera->getProjectionTransform());
	node->material->getParams()->updateParams(); //can be sped up by doing this differently
	
	node->material->bindTextures();
	node->material->bindConstants(); //TODO this needs tweeking
	
	if ( boundPixelShader != pixShader )
	{
		setPixelShader(pixShader);
		boundPixelShader = pixShader;
	}
	
	setRasterizerState(node->material->rasterState);
	setDepthStencilState(node->material->depthStencilState);
	
	drawTriangles(node->mesh->numFaces);
}


void Renderer::renderLabel(TargetChains chain, const Camera* camera, const GraphicObjectNode* node)
{
	if ( node->getLabel().length() == 0 )
		return;

	Vec<int> pos(0,0,0);

	Color bgColor = node->mesh->getColor();
	Color fgColor(1.0f,1.0f,1.0f,1.0f);

	if ( bgColor.r + bgColor.g + bgColor.b > 1.5f )
		fgColor = Color(0.0f,0.0f,0.0f,1.0f);

	Vec<float> centerOfmassVec = node->mesh->getCenterOfMass();
	const Eigen::Vector3f com(centerOfmassVec.x,centerOfmassVec.y,centerOfmassVec.z);

	const Vec<int>& size = getViewportSize(chain);
	//const Vec<int>& size = viewportSize[chain];

	const Eigen::Vector3f v2D = projectPoint(com,0.0f,0.0f,(float)size.x,(float)size.y,0.0f,1.0f,
		camera->getProjectionTransform(),camera->getViewTransform(),node->getLocalToWorld());

	pos.x = (int)v2D.x();
	pos.y = (int)v2D.y();

	textRenderer->drawString(node->getLabel(), pos, fgColor, bgColor);
}

float clamp(float x, float minVal, float maxVal)
{
	return (x > minVal) ? ((x < maxVal) ? (x) : (maxVal)) : (minVal);
}

void Renderer::renderScaleValue(TargetChains chain, const Camera* camera)
{
	if ( !volInfo )
		return;

	const Vec<int>& viewSize = getViewportSize(chain);
	//const Vec<int>& viewSize = viewportSize[chain];

	float sz = camera->getVolUnitsPerPix();

	Vec<size_t> dims = volInfo->getDims();
	Vec<float> volSize = volInfo->getPhysSize();
	sz *= volSize.maxValue()/2.0f;

	const float maxBar = 120.0f;
	const float bestBar = 100.0f;
	const float minBar = 40.0f;

	const float checkUnits[] = {1.0f,2.0f,3.0f,4.0f,5.0f};
	const int numCheck = ARRAY_SIZE(checkUnits);

	float maxUnits = maxBar * sz;
	float bestUnits = bestBar * sz;
	float minUnits = minBar * sz;

	const float infty = std::numeric_limits<float>::infinity();

	int minPow = (int)floor(log10f(minUnits));
	int maxPow = (int)floor(log10f(maxUnits));

	float bestDist = infty;
	float closestUnits = 0.0f;
	for ( int i=minPow; i <= maxPow; ++i )
	{
		for ( int j=0; j < numCheck; ++j )
		{
			float units = checkUnits[j] * pow(10.0f,i);
			float dist = abs(units - bestUnits);

			if ( dist < bestDist )
			{
				closestUnits = units;
				bestDist = dist;
			}
		}
	}

	int charOffY = textRenderer->getFontHeight();
	if(scaleTextOn)
	{
		// TODO: Can make generalized utf-8 char if we use the a more general atlas bake
		char buff[36];
		if( closestUnits >= 1.0f )
			snprintf(buff, sizeof(buff), "%.0f%cm", closestUnits, 'u');
		else if( closestUnits >= 0.1f)
			snprintf(buff, sizeof(buff), "%.1f%cm", closestUnits, 'u');
		else
			snprintf(buff, sizeof(buff), "%.2f%cm", closestUnits, 'u');

		Vec<int> textPos(viewSize.x-110, viewSize.y-5,0);
		textRenderer->drawString(buff, textPos);
	}

	int barWidth = round(closestUnits / sz);
	int barheight = 10;

	Vec<int> tl(viewSize.x-85-barWidth/2, viewSize.y-charOffY-5, 0);
	Vec<int> size(barWidth, barheight, 0);

	textRenderer->drawRect(tl, size, Color(1.0f,1.0f,1.0f,1.0f));
}

void Renderer::renderFrameNum(TargetChains chain)
{
	char buff[36];
	snprintf(buff, sizeof(buff), "Frame:%d", currentFrame+1);

	const Vec<int>& viewSize = getViewportSize(chain);
	//const Vec<int>& viewSize = viewportSize[chain];

	int charOffY = textRenderer->getFontHeight();
	Vec<int> screenPos(viewSize.x-120, charOffY+3, 0);
	textRenderer->drawString(buff, screenPos);
}

void Renderer::renderFPS(TargetChains chain)
{
	uint64_t totalTimes = 0;
	uint64_t startTime  = 0;
	uint64_t preTime	  = 0;
	uint64_t mainTime   = 0;
	uint64_t postTime  = 0;
	uint64_t gdiTime   = 0;
	uint64_t endTime   = 0;

	double avgFrame = 0;
	double avgStart = 0;
	double avgPre = 0;
	double avgMain = 0;
	double avgPost = 0;
	double avgGdi = 0;
	double avgEnd = 0;

	for(int i = 0; i<NUM_TIMES; ++i)
		totalTimes += frameTimes[i];

	avgFrame = double(totalTimes)/NUM_TIMES;

	if(statsOn)
	{
		for(int i = 0; i<NUM_TIMES; ++i)
		{
			startTime += startTimes[i];
			preTime += preTimes[i];
			mainTime += mainTimes[i];
			postTime += postTimes[i];
			gdiTime += gdiTimes[i];
			endTime += endTimes[i];
		}

		avgStart = double(startTime)/NUM_TIMES;
		avgPre = double(preTime)/NUM_TIMES;
		avgMain = double(mainTime)/NUM_TIMES;
		avgPost = double(postTime)/NUM_TIMES;
		avgGdi = double(gdiTime)/NUM_TIMES;
		avgEnd = double(endTime)/NUM_TIMES;
	}

	char buff[36];
	double fps = (avgFrame > 0.0) ? (1000.0 / avgFrame) : 0.0;
	if (fps < 0.1)
		snprintf(buff, sizeof(buff), "FPS:%0.3f", fps);
	else if (fps < 1.0)
		snprintf(buff, sizeof(buff), "FPS:%0.2f", fps);
	else if (fps < 10.0)
		snprintf(buff, sizeof(buff), "FPS:%0.1f", fps);
	else
		snprintf(buff, sizeof(buff), "FPS:%.0f", fps);

	int charOffY = textRenderer->getFontHeight();
	textRenderer->drawString(buff, Vec<int>(20,charOffY+5,0));

	if(statsOn)
	{
		snprintf(buff, sizeof(buff), "Start:   %.3fms", avgStart);
		textRenderer->drawString(buff, Vec<int>(20, 2*charOffY+5, 0));

		snprintf(buff, sizeof(buff), "Pre:     %.3fms", avgPre);
		textRenderer->drawString(buff, Vec<int>(20, 3*charOffY+5, 0));

		snprintf(buff, sizeof(buff), "Main:    %.3fms", avgMain);
		textRenderer->drawString(buff, Vec<int>(20, 4*charOffY+5, 0));

		snprintf(buff, sizeof(buff), "Post:    %.3fms", avgPost);
		textRenderer->drawString(buff, Vec<int>(20, 5*charOffY+5, 0));

		snprintf(buff, sizeof(buff), "Overlay: %.3fms", avgGdi);
		textRenderer->drawString(buff, Vec<int>(20, 6*charOffY+5, 0));

		snprintf(buff, sizeof(buff), "Full:    %.3fms", avgFrame);
		textRenderer->drawString(buff, Vec<int>(20, 7*charOffY+5, 0));

		snprintf(buff, sizeof(buff), "Present: %.3fms", avgEnd);
		textRenderer->drawString(buff, Vec<int>(20, 8*charOffY+5, 0));
	}
}

const SwapChainTarget* Renderer::getSwapChain() const
{
	return static_cast<SwapChainTarget*>(renderChains[TargetChains::Screen][RenderTargetTypes::DefaultRT].get());
}

void Renderer::setVertexShader(GpuVertexShaderHandle shader)
{
	// Binds the shader with its input layout and the shared transform constants
	gpuDevice->setVertexShader(shader, vertexShaderConstBuffer);
}

void Renderer::setRasterizerState(GpuRasterStateHandle rasterState)
{
	gpuDevice->setRasterizerState(rasterState);
}

void Renderer::setPixelShader(GpuPixelShaderHandle shader)
{
	gpuDevice->setPixelShader(shader);
}

void Renderer::setDepthStencilState(GpuDepthStateHandle depthStencilState)
{
	gpuDevice->setDepthStencilState(depthStencilState);
}

void Renderer::setGeometry(VertexLayout layout, GpuBufferHandle vertexBuffer, GpuBufferHandle indexBuffer)
{
	gpuDevice->setGeometry(vertexBuffer, (uint32_t)layout.getVertSize(), indexBuffer);
}

void Renderer::drawTriangles(size_t numFaces)
{
	gpuDevice->drawIndexed((uint32_t)(3*numFaces));
}

void Renderer::setPixelShaderConsts(GpuBufferHandle buffer)
{
	gpuDevice->setPixelConstantBuffer(buffer);
}

GpuRasterStateHandle Renderer::getRasterizerState(bool wireframe, GpuCullMode cullFaces)
{
	if ( !gpuDevice )
		return GpuRasterStateHandle();

	return gpuDevice->getRasterizerState(wireframe, cullFaces);
}

GpuDepthStateHandle Renderer::getDepthStencilState(bool depthTest)
{
	if ( !gpuDevice )
		return GpuDepthStateHandle();

	return gpuDevice->getDepthStencilState(depthTest);
}

void Renderer::setPixelShaderTextures(int startIdx, int length, const GpuTextureHandle* textures, const GpuSamplerHandle* samplers)
{
	if ( length <= 0 )
		return;

	gpuDevice->setPixelTexturesAndSamplers((uint32_t)startIdx, textures, samplers, (uint32_t)length);
}

void Renderer::initVolumeInfo(int numFrames, int numChannels, Vec<size_t> dims, Vec<float> physSize, bool columnMajor)
{
	SAFE_DELETE(volInfo);

	rootScene->initRenderSectionNodes(Section::Main, numFrames);
	volInfo = new VolumeInfo(this, numFrames, numChannels, dims, physSize, columnMajor);
}

Eigen::Matrix4f Renderer::getRootWorldRotation()
{
	return rootScene->getWorldRotation();
}

int Renderer::getPolygon(Vec<float> pnt, Vec<float> direction)
{
	//WaitForSingleObject(mutexDevice,INFINITE);
	float depth;
	SceneNode* node = rootScene->pickNode(pnt, direction, currentFrame, GraphicObjectTypes::Polygons, depth);
	//ReleaseMutex(mutexDevice);

	if ( !node )
		return -1;

	return node->getIndex();
}

void Renderer::setViewportSize(Vec<int> sizeIn, TargetChains selectChain)
{
	viewportSize[selectChain] = sizeIn;
	scaledViewSize[selectChain] = (sizeIn * 100) / dpiScale[selectChain];
}

const Vec<int>& Renderer::getViewportSize(TargetChains selectChain) const
{
	return scaledViewSize[selectChain];
}

const Vec<int>& Renderer::viewPortSize(TargetChains selectChain) const
{
	return getViewportSize(selectChain);
}

void Renderer::resizeViewPort(Vec<int> sizeIn, TargetChains selectChain)
{
	setViewportSize(sizeIn, selectChain);

	for ( int i=0; i < RenderTargetTypes::NumRT; ++i )
		renderChains[selectChain][i]->resizeTarget(getViewportSize(selectChain).x, getViewportSize(selectChain).y);

	for ( int i=0; i < DepthTargetTypes::NumDT; ++i )
		depthChains[selectChain][i]->resizeDepth(getViewportSize(selectChain).x, getViewportSize(selectChain).y);

	resetViewPort(selectChain);
}

void Renderer::flushContext()
{
	boundVertexShader = GpuVertexShaderHandle();
	boundPixelShader = GpuPixelShaderHandle();

	if ( gpuDevice )
		gpuDevice->flush();
}

void Renderer::resetViewPort(TargetChains selectChain)
{
	GpuViewport vp;
	vp.x = 0.0f;
	vp.y = 0.0f;
	vp.width = (float)getViewportSize(selectChain).x;
	vp.height = (float)getViewportSize(selectChain).y;
	vp.minDepth = 0.0f;
	vp.maxDepth = 1.0f;

	gpuDevice->setViewport(vp);

	lastChain = selectChain;
}

void Renderer::setCurrentFrame(int frame)
{
	int numFrames = static_cast<int>(rootScene->getNumFrames());
	if (numFrames <= 0)
	{
		currentFrame = 0;
		return;
	}

	if (frame >= numFrames)
		frame = numFrames - 1;

	if (frame < 0)
		frame = 0;

	currentFrame = static_cast<unsigned int>(frame);
}

void Renderer::incrementFrame()
{
	unsigned int numFrames = rootScene->getNumFrames();
	if (numFrames == 0)
		return;

	++currentFrame;
	if (currentFrame >= numFrames)
	{
		currentFrame = 0;
		if (context != nullptr && context->capture)
		{
			context->capture = false;
			context->play = false;
		}
	}

	if (context != nullptr)
		context->msgQueueToMex.addMessage("timeChange",currentFrame+1);
}

void Renderer::decrementFrame()
{
	if (currentFrame!=0)
		--currentFrame;

	if (context != nullptr)
		context->msgQueueToMex.addMessage("timeChange",currentFrame+1);
}

unsigned int Renderer::getNumberOfFrames()
{
	return rootScene->getNumFrames();
}

void Renderer::resetRootWorldTransform()
{
	rootScene->resetWorldTransform();
}

void Renderer::setClipChunkPercent(float ccp)
{
	clipChunkPercent = ccp;
}

void Renderer::setNumPlanes(int numPlanesIn)
{
	if (numPlanes < numPlanesIn)
		numPlanes = numPlanesIn;
}

void Renderer::setWorldOrigin(Vec<float> org)
{
	rootScene->updateTranslation(org);
}

void Renderer::setWorldRotation(const Eigen::Matrix4f& rotation)
{
	rootScene->updateRotation(rotation);
}

void Renderer::setDpiScale(int scale, TargetChains selectChain)
{
	dpiScale[selectChain] = scale;

	resizeViewPort(viewportSize[selectChain], selectChain);
}


Camera* Renderer::getMeshCamera() const
{
	return (context != nullptr) ? context->cameraDefaultMesh.get() : nullptr;
}

Camera* Renderer::getWidgetCamera() const
{
	return (context != nullptr) ? context->cameraWidget.get() : nullptr;
}

Camera* Renderer::getTextCamera() const
{
	return (context != nullptr) ? context->cameraText.get() : nullptr;
}

bool Renderer::captureWindowPixels(std::vector<uint8_t>& pixelsOut, Vec<size_t>& dims)
{
	// Run a full render to capture render target chain
	renderAll(TargetChains::Capture);

	std::shared_ptr<ReadbackRenderTarget> readback = std::static_pointer_cast<ReadbackRenderTarget>(renderChains[TargetChains::Capture][RenderTargetTypes::DefaultRT]);

	dims = readback->getDims();
	return readback->capture(pixelsOut);
}

unsigned char* Renderer::captureWindow(Vec<size_t>& dims)
{
	std::vector<uint8_t> pixels;
	if ( !captureWindowPixels(pixels, dims) || pixels.empty() )
		return NULL;

	// The caller owns the returned buffer
	unsigned char* outData = new unsigned char[pixels.size()];
	std::memcpy(outData, pixels.data(), pixels.size());

	return outData;
}

long Renderer::captureWindow(std::string* filenameOut)
{
	char capturePath[1024];

	++captureCounter;

	std::snprintf(capturePath, sizeof(capturePath), "%s/%s_%05d.png", captureFilePath.c_str(), captureFileName.c_str(), captureCounter);

	if (filenameOut!=NULL)
		*filenameOut = capturePath;

	Vec<size_t> dims;
	std::vector<uint8_t> bmpData;
	if ( !captureWindowPixels(bmpData, dims) || bmpData.empty() )
		return -1;

	// TODO: Seems like the capture volume alpha is like 0.5, should figure out why
	// HACK: Just make sure whole image is alpha 1.0
	const size_t pxsize = ReadbackRenderTarget::pixelSize;
	for (size_t i=0; i < dims.x*dims.y; ++i)
	{
		bmpData[pxsize*i+3] = 255;
	}

	// stbi_write_png returns non-zero on success
	int written = stbi_write_png(capturePath, static_cast<int>(dims.x), static_cast<int>(dims.y), static_cast<int>(pxsize), bmpData.data(), 0);

	return (written != 0) ? 0 : -1;
}
