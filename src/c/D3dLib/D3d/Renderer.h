////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#pragma once
#include "Global/Vec.h"
#include "D3d/VertexLayouts.h"
#include "Rhi/IGpuDevice.h"

#include <Eigen/Dense>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>
#include <map>
#include <string>
#include <memory>

class Camera;
class MeshPrimitive;
class Material;
class MaterialParameters;
class VolumeParams;
class SceneNode;
class RootSceneNode;
class GraphicObjectNode;
class RenderFilter;
class RenderTarget;
class DepthTarget;
class SwapChainTarget;
class TextRenderer;
class VolumeInfo;
class ViewerContext;

enum GraphicObjectTypes
{
	Group,
	Widget,
	Polygons,
	Border,
	Text,
	OriginalVolume,
	ProcessedVolume,
	NumGO
};

enum TargetChains
{
	Screen = 0,
	Capture = 1,
	NumTC
};

enum RenderTargetTypes
{
	NoneRT = -1,
	DefaultRT = 0,
	NumRT
};

enum DepthTargetTypes
{
	NoneDT = -1,
	DefaultDT = 0,
	NumDT
};

class Renderer
{
	friend class TextRenderer;
public:
	enum Section
	{
		Pre,
		Main,
		Post,
		SectionEnd
	};

	struct VertexShaderConstBuffer
	{
		// The shaders use mul(rowVector, matrix), so each of these holds the
		// TRANSPOSE of the column-vector transform (assign M.transpose()).
		//
		// The members are DontAlign on purpose. Eigen::Matrix4f is aligned to
		// EIGEN_MAX_STATIC_ALIGN_BYTES, which is 32 on AVX targets and 64 on
		// AVX-512 ones, and that would pad this struct past the 208 bytes the
		// shaders expect.
		Eigen::Matrix<float, 4, 4, Eigen::ColMajor | Eigen::DontAlign> worldTransform;
		Eigen::Matrix<float, 4, 4, Eigen::ColMajor | Eigen::DontAlign> viewTransform;
		Eigen::Matrix<float, 4, 4, Eigen::ColMajor | Eigen::DontAlign> projectionTransform;
		Eigen::Matrix<float, 4, 1, Eigen::ColMajor | Eigen::DontAlign> depthPeelPlanes;
	};
	// Must match the VSConstantBuffer layout in the HLSL shaders byte-for-byte
	static_assert(sizeof(VertexShaderConstBuffer) == 208);
	static_assert(alignof(VertexShaderConstBuffer) == alignof(float));
	static_assert(offsetof(VertexShaderConstBuffer, worldTransform) == 0);
	static_assert(offsetof(VertexShaderConstBuffer, viewTransform) == 64);
	static_assert(offsetof(VertexShaderConstBuffer, projectionTransform) == 128);
	static_assert(offsetof(VertexShaderConstBuffer, depthPeelPlanes) == 192);

	static const float cornerVolumeDist;

	// ctx is the viewer this renderer belongs to (non-owning). It supplies the
	// cameras and receives error/status messages. It may be null, in which case
	// nothing is reported and camera-dependent passes are skipped.
	//
	// device is the GPU backend to draw through. Null selects the platform's
	// default device, created in init(). The renderer owns the device and
	// initializes it.
	explicit Renderer(ViewerContext* ctx = nullptr, std::unique_ptr<IGpuDevice> device = nullptr);
	~Renderer();

	Renderer(const Renderer&) = delete;
	Renderer& operator=(const Renderer&) = delete;

//////////////////////////////////////////////////////////////////////////
// Class setup including getters and setters
//////////////////////////////////////////////////////////////////////////
	// nativeWindowHandle is the platform's opaque window handle (an HWND on
	// Windows, a CAMetalLayer* or NSView* on macOS). Null renders headless,
	// into a windowless swap chain.
	// Returns 0 on success and -1 on failure.
	long init(std::string rootDir, Vec<int> viewportSizeIn, void* nativeWindowHandle = nullptr);

	// The GPU backend every render resource of this renderer lives on. Null
	// until init() when no device was injected.
	IGpuDevice* getDevice() const { return gpuDevice.get(); }

	// Name of the graphics API in use (e.g. "DirectX 11", "Metal"); empty
	// until a device exists.
	std::string getBackendName() const;

//Setters
	void setRendering(bool rendering){isRendering = rendering;}
	void setCurrentFrame(int frame);
	void incrementFrame();
	void decrementFrame();
	unsigned int getNumberOfFrames();

	void attachToRootScene(SceneNode* sceneIn, Section section, int frame);
	void removeSceneObjects(GraphicObjectTypes type);
	GraphicObjectNode* findSceneObject(GraphicObjectTypes type, int index);
	std::map<int,GraphicObjectNode*>& allSceneObjects(GraphicObjectTypes type);

	void clearVertexShaderList();
	void clearPixelShaderList();
	void clearFallbackShaders();

	const Vec<int>& viewPortSize(TargetChains selectChain = TargetChains::Screen) const;
	void resizeViewPort(Vec<int> sizeIn, TargetChains selectChain = TargetChains::Screen);
	void flushContext();

	void updateShaderParams(const void* params, size_t size, GpuBufferHandle buffer);
	void setPixelShaderConsts(GpuBufferHandle buffer);
	void setPixelShaderTextures(int startIdx, int length, const GpuTextureHandle* textures, const GpuSamplerHandle* samplers);

	void initVolumeInfo(int numFrames, int numChannels, Vec<size_t> dims, Vec<float> physSize, bool columnMajor);

	void setWorldOrigin(Vec<float> org);
	void setWorldRotation(const Eigen::Matrix4f& rotation);
	void resetRootWorldTransform();
	
	void setDpiScale(int scale, TargetChains selectChain);
	void setClipChunkPercent(float ccp);
	void setNumPlanes(int numPlanes); //TODO this could be changed to be smarter about where to peel from
	void setLabels(bool on){labelsOn=on;}
	void toggleLabels(){labelsOn = !labelsOn;}
	void setFrameNumOn(bool on) { frameNumOn = on; }
	void toggleFrameNum() { frameNumOn = !frameNumOn; }
	void setscaleTextOn(bool on) { scaleTextOn = on; }
	void togglescaleText() { scaleTextOn = !scaleTextOn; }
	void setscaleBarOn(bool on) { scaleBarOn = on; }
	void togglescaleBar() { scaleBarOn = !scaleBarOn; }
	void setfpsOn(bool on) { fpsOn = on; }
	void togglefps() { fpsOn = !fpsOn; }
	void togglestats();
	void setCaptureFilePath(std::string fp){ captureFilePath = fp; }
	void setCaptureFileName(std::string fn){ captureFileName = fn; }

	void setBackgroundColor(Vec<float> background) { backgroundColor = background; }
	void setBorderColor(Vec<float> border) { borderColor = border; }

//Getters
	int updateRegisteredShaders();
	int registerVertexShader(const std::string& filename, const std::string& entrypoint, VertexLayout layout,
		const std::map<std::string,std::string>& variables = std::map<std::string,std::string>());

	int registerPixelShader(const std::string& filename, const std::string& entrypoint,
		const std::map<std::string,std::string>& variables = std::map<std::string,std::string>());

	VolumeInfo* getVolumeInfo(){ return volInfo; }
	Eigen::Matrix4f getRootWorldRotation();

	int getPolygon(Vec<float> pnt, Vec<float> direction);
	float getClipChunkPercent(){return clipChunkPercent;}
	// Renders the capture chain and writes it to the next numbered PNG.
	// Returns 0 on success and -1 on failure.
	long captureWindow(std::string* filenameOut);
	// Renders the capture chain and returns its RGBA pixels in a new[] buffer
	// that the caller owns (null on failure).
	unsigned char* captureWindow(Vec<size_t>& dims);

	std::string getDllDir() { return dllRoot; }

	ViewerContext* getContext() const { return context; }

	// Cameras are owned by the viewer context; these return null without one
	Camera* getMeshCamera() const;
	Camera* getWidgetCamera() const;
	Camera* getTextCamera() const;

//////////////////////////////////////////////////////////////////////////
// Rendering to screen
//////////////////////////////////////////////////////////////////////////
	void forceUpdate() { isDirty = true; }
	bool needsUpdate(){return (isRendering && isDirty);}

	void renderUpdate();

	void renderAll(TargetChains renderChain);
	void startRender(TargetChains renderChain);

	void renderBackground(TargetChains renderChain);
	void renderPolygons(TargetChains renderChain);
	void renderVolume(TargetChains renderChain);
	void renderWidget(TargetChains renderChain);
	void renderTextOverlays(TargetChains renderChain);

	void endRender(TargetChains renderChain);

//////////////////////////////////////////////////////////////////////////
// Resource setup for external classes
//////////////////////////////////////////////////////////////////////////
	// These return an empty handle on failure (and without a device). Textures,
	// samplers and render/depth targets are created directly on getDevice().
	GpuBufferHandle createVertexBuffer(GpuBufferAccess access, size_t bufferSize, const void* initData);
	GpuBufferHandle createIndexBuffer(GpuBufferAccess access, const std::vector<Vec<unsigned int>>& faces);
	GpuBufferHandle createConstantBuffer(size_t size);

	// Rewrites the start of a DynamicWrite buffer
	bool updateDynamicBuffer(GpuBufferHandle buffer, const void* data, size_t size);
	void destroyBuffer(GpuBufferHandle buffer);

	// Pipeline states are cached and owned by the device
	GpuRasterStateHandle getRasterizerState(bool wireframe, GpuCullMode cullFaces);
	GpuDepthStateHandle getDepthStencilState(bool depthTest);

	void detachTargets();
	void attachTargets(TargetChains chain, RenderTargetTypes rt, DepthTargetTypes dt);

	void clearRenderTarget(TargetChains chain, RenderTargetTypes rt, Vec<float> clearColor);
	void clearDepthTarget(TargetChains chain, DepthTargetTypes dt, float clearDepth);

	float FrontClipPos() const;
	void FrontClipPos(float val);
	float BackClipPos() const;
	void BackClipPos(float val);
private:
	bool initDevice();
	void initDepthStencils();
	void initRenderTargets(void* nativeWindowHandle);
	void resetViewPort(TargetChains selectChain);

	void releaseDepthStencils();
	void releaseRenderTargets();
	void releaseDevice();

	void initFallbackShaders();
	void updateVertexShader(int entryIdx);
	void updatePixelShader(int entryIdx);

	void setVertexShader(GpuVertexShaderHandle shader);
	void setRasterizerState(GpuRasterStateHandle rasterState);
	void setPixelShader(GpuPixelShaderHandle shader);
	void setDepthStencilState(GpuDepthStateHandle depthStencilState);
	void setGeometry(VertexLayout layoutInfo, GpuBufferHandle vertexBuffer, GpuBufferHandle indexBuffer);
	void drawTriangles(size_t numFaces);

	// These return an empty handle (after reporting the compiler output) on failure
	GpuVertexShaderHandle compileVertexShader(const std::string& filename, const std::string& functionName,
		const std::map<std::string, std::string>& variables, const std::vector<GpuVertexAttribute>& layoutDesc);

	GpuPixelShaderHandle compilePixelShader(const std::string& filename, const std::string& functionName,
		const std::map<std::string, std::string>& variables);

	std::string preprocessShader(const std::string& shader, const std::map<std::string, std::string>& repVars);
	// Reads a shader file and substitutes its $variables
	std::string loadShaderSource(const std::string& filename, const std::map<std::string, std::string>& repVars);
	void reportShaderError(const std::string& filename, const std::string& errText);
	// Full path of a shader source for the device in use: its file extension
	// selects the shading language (.hlsl, .metal, ...)
	std::string getShaderPath(const std::string& shaderName) const;

	// Renders the capture chain and reads it back as RGBA rows
	bool captureWindowPixels(std::vector<uint8_t>& pixelsOut, Vec<size_t>& dims);

	void renderNode(const Camera* camera, const GraphicObjectNode* node, float frontClip=-10, float backClip=10);

	void renderLabel(TargetChains chain, const Camera* camera, const GraphicObjectNode* node);
	void renderScaleValue(TargetChains chain, const Camera* camera);
	void renderFrameNum(TargetChains chain);
	void renderFPS(TargetChains chain);

	const SwapChainTarget* getSwapChain() const;

	// Used internally by resizeViewport and init to set dpiScaled size of viewport
	void setViewportSize(Vec<int> sizeIn, TargetChains selectChain);
	const Vec<int>& getViewportSize(TargetChains selectChain) const;


	//Member variables 

	// Declared first so it is destroyed last: every other member that owns a
	// GPU handle must be able to release it through this device.
	std::unique_ptr<IGpuDevice> gpuDevice;
	bool deviceReady;

	ViewerContext* context;

	bool isDirty;
	bool isRendering;

	TargetChains lastChain;
	// Percentage of resolution reduction relative to pixel size of window (e.g. 200% => 1920x1080 / 2.0 = 960x540)
	int dpiScale[TargetChains::NumTC];
	Vec<int> viewportSize[TargetChains::NumTC];
	Vec<int> scaledViewSize[TargetChains::NumTC];

	Vec<float> backgroundColor;
    Vec<float> borderColor;

    VolumeInfo* volInfo;

	GpuBufferHandle vertexShaderConstBuffer;
	GpuVertexShaderHandle boundVertexShader;
	GpuPixelShaderHandle boundPixelShader;
	
	std::map<std::string,int> pixelShaderMap;
	std::map<std::string,int> vertexShaderMap;

	struct VertexShaderEntry
	{
		bool error;

		std::filesystem::file_time_type update;

		std::string filename;
		std::string entryFunc;
		std::map<std::string,std::string> vars;

		VertexLayout layoutInfo;

		// Carries its vertex input layout with it
		GpuVertexShaderHandle shader;
	};

	struct PixelShaderEntry
	{
		bool error;

		std::filesystem::file_time_type update;

		std::string filename;
		std::string entryFunc;
		std::map<std::string,std::string> vars;

		GpuPixelShaderHandle shader;
	};

	std::vector<VertexShaderEntry> vertexShaderRegistry;
	std::vector<PixelShaderEntry> pixelShaderRegistry;

	std::map<VertexLayout::Types, GpuVertexShaderHandle> fallbackVSs;
	GpuPixelShaderHandle fallbackPS;

	// Scene objects
	//TODO: Should probably put cameras in the scene
	RootSceneNode* rootScene;
	TextRenderer* textRenderer;

	unsigned int currentFrame;
	float clipChunkPercent;
	float frontClipPos;
	float backClipPos;
	int numPlanes;
	bool labelsOn;
	bool frameNumOn;
	bool scaleTextOn;
	bool scaleBarOn;
	bool fpsOn;
	bool statsOn;
	std::string captureFilePath;
	std::string captureFileName;
	std::string dllRoot;

	// Sequence number for capture file names
	int captureCounter{0};

	static const int NUM_TIMES = 20;
	uint64_t frameTimes[NUM_TIMES];
	uint64_t startTimes[NUM_TIMES];
	uint64_t preTimes[NUM_TIMES];
	uint64_t mainTimes[NUM_TIMES];
	uint64_t postTimes[NUM_TIMES];
	uint64_t gdiTimes[NUM_TIMES];
	uint64_t endTimes[NUM_TIMES];
	int curTimeIdx;

private:
	std::shared_ptr<RenderTarget> renderChains[TargetChains::NumTC][RenderTargetTypes::NumRT];
	std::shared_ptr<DepthTarget> depthChains[TargetChains::NumTC][DepthTargetTypes::NumDT];
};
