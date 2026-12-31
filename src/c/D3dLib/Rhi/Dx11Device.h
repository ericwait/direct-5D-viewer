////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

// Direct3D 11 implementation of IGpuDevice.
//
// This header and Dx11Device.cpp are the only files in D3dLib allowed to see
// the Direct3D / DXGI / Win32 headers. Nothing else should include this file:
// obtain a device through createDefaultGpuDevice() (IGpuDevice.h).

#pragma once

#ifdef _WIN32

#include "Rhi/IGpuDevice.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <d3d11.h>
#include <DXGI1_2.h>

#include <unordered_map>

class Dx11Device : public IGpuDevice
{
public:
	Dx11Device();
	~Dx11Device() override;

	Dx11Device(const Dx11Device&) = delete;
	Dx11Device& operator=(const Dx11Device&) = delete;

	bool initialize(std::string& errorOut) override;
	void flush() override;

	const char* backendName() const override { return "DirectX 11"; }
	const char* shaderExtension() const override { return ".hlsl"; }

	GpuSwapChainHandle createSwapChain(void* nativeWindowHandle, uint32_t width, uint32_t height, GpuTextureFormat format) override;
	bool resizeSwapChain(GpuSwapChainHandle sc, uint32_t width, uint32_t height) override;
	GpuRenderTargetHandle getSwapChainRenderTarget(GpuSwapChainHandle sc) override;
	void presentSwapChain(GpuSwapChainHandle sc, uint32_t syncInterval) override;
	void destroySwapChain(GpuSwapChainHandle sc) override;

	GpuRenderTargetHandle createReadbackTarget(uint32_t width, uint32_t height, GpuTextureFormat format) override;
	bool readbackRenderTarget(GpuRenderTargetHandle rt, std::vector<uint8_t>& outPixels) override;
	void destroyRenderTarget(GpuRenderTargetHandle rt) override;

	GpuDepthTargetHandle createDepthTarget(uint32_t width, uint32_t height) override;
	void destroyDepthTarget(GpuDepthTargetHandle dt) override;

	GpuBufferHandle createBuffer(GpuBufferUsage usage, GpuBufferAccess access, size_t byteSize, const void* initData) override;
	void updateBuffer(GpuBufferHandle buf, const void* data, size_t byteSize) override;
	bool updateDynamicBuffer(GpuBufferHandle buf, const void* data, size_t byteSize) override;
	void destroyBuffer(GpuBufferHandle buf) override;

	GpuTextureHandle createTexture2D(uint32_t width, uint32_t height, GpuTextureFormat format, const void* initData, uint32_t rowPitch) override;
	GpuTextureHandle createTexture3D(uint32_t width, uint32_t height, uint32_t depth, GpuTextureFormat format, const void* initData, uint32_t rowPitch, uint32_t slicePitch) override;
	void destroyTexture(GpuTextureHandle tex) override;
	GpuSamplerHandle createSampler(GpuFilterMode filter) override;
	void destroySampler(GpuSamplerHandle smp) override;

	GpuVertexShaderHandle compileVertexShader(const std::string& source, const std::string& entryPoint, const std::vector<GpuVertexAttribute>& layout, std::string& errorOut) override;
	void destroyVertexShader(GpuVertexShaderHandle vs) override;
	GpuPixelShaderHandle compilePixelShader(const std::string& source, const std::string& entryPoint, std::string& errorOut) override;
	void destroyPixelShader(GpuPixelShaderHandle ps) override;
	GpuRasterStateHandle getRasterizerState(bool wireframe, GpuCullMode cullMode) override;
	GpuDepthStateHandle getDepthStencilState(bool depthTest) override;

	void setViewport(const GpuViewport& vp) override;
	void setRenderTargets(GpuRenderTargetHandle rt, GpuDepthTargetHandle dt) override;
	void clearRenderTarget(GpuRenderTargetHandle rt, float r, float g, float b, float a) override;
	void clearDepthTarget(GpuDepthTargetHandle dt, float depth) override;
	void setVertexShader(GpuVertexShaderHandle vs, GpuBufferHandle vsConstBuffer) override;
	void setPixelShader(GpuPixelShaderHandle ps) override;
	void setPixelConstantBuffer(GpuBufferHandle psConstBuffer) override;
	void setPixelTexturesAndSamplers(uint32_t startSlot, const GpuTextureHandle* textures, const GpuSamplerHandle* samplers, uint32_t count) override;
	void setRasterizerState(GpuRasterStateHandle state) override;
	void setDepthStencilState(GpuDepthStateHandle state) override;
	void setGeometry(GpuBufferHandle vb, uint32_t stride, GpuBufferHandle ib) override;
	void drawIndexed(uint32_t indexCount) override;

private:
	struct BufferEntry
	{
		ID3D11Buffer* buffer = nullptr;
		size_t byteSize = 0;
		GpuBufferAccess access = GpuBufferAccess::Default;
	};

	struct RenderTargetEntry
	{
		ID3D11RenderTargetView* view = nullptr;

		// The rendered surface of a readback target or an offscreen swap chain,
		// and (readback targets only) its CPU-readable copy
		ID3D11Texture2D* renderSurface = nullptr;
		ID3D11Texture2D* stagingSurface = nullptr;

		uint32_t width = 0;
		uint32_t height = 0;
		GpuTextureFormat format = GpuTextureFormat::RGBA8Unorm;

		// Back-buffer targets live and die with their swap chain
		bool ownedBySwapChain = false;
	};

	struct SwapChainEntry
	{
		// Null for an offscreen (headless) swap chain, which renders into a plain
		// texture owned by its render target entry and never presents
		IDXGISwapChain1* swapChain = nullptr;
		DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
		GpuRenderTargetHandle renderTarget;
	};

	struct VertexShaderEntry
	{
		ID3D11VertexShader* shader = nullptr;
		ID3D11InputLayout* layout = nullptr;
	};

	uint32_t newId() { return nextId++; }

	bool createBlendState();
	ID3D11RenderTargetView* createBackBufferView(IDXGISwapChain1* swapChain);
	bool createOffscreenSurface(uint32_t width, uint32_t height, DXGI_FORMAT format, ID3D11Texture2D** surfaceOut, ID3D11RenderTargetView** viewOut);
	static void releaseRenderTarget(RenderTargetEntry& entry);
	void releaseAll();

	ID3D11Buffer* findBuffer(GpuBufferHandle buf) const;

	// Ids are unique across every resource type and never reused
	uint32_t nextId = 1;

	D3D_FEATURE_LEVEL featureLevel = D3D_FEATURE_LEVEL_10_0;

	ID3D11Device* device = nullptr;
	ID3D11DeviceContext* context = nullptr;
	IDXGIFactory2* factory = nullptr;

	ID3D11BlendState* blendState = nullptr;

	std::unordered_map<uint32_t, BufferEntry> buffers;
	std::unordered_map<uint32_t, ID3D11ShaderResourceView*> textures;
	std::unordered_map<uint32_t, ID3D11SamplerState*> samplers;
	std::unordered_map<uint32_t, RenderTargetEntry> renderTargets;
	std::unordered_map<uint32_t, ID3D11DepthStencilView*> depthTargets;
	std::unordered_map<uint32_t, SwapChainEntry> swapChains;
	std::unordered_map<uint32_t, VertexShaderEntry> vertexShaders;
	std::unordered_map<uint32_t, ID3D11PixelShader*> pixelShaders;

	// Pipeline state objects by handle id, and the cache from their creation
	// flags to that id
	std::unordered_map<uint32_t, ID3D11RasterizerState*> rasterStates;
	std::unordered_map<uint32_t, ID3D11DepthStencilState*> depthStencilStates;
	std::unordered_map<uint32_t, uint32_t> rasterStateCache;
	std::unordered_map<uint32_t, uint32_t> depthStencilStateCache;
};

#endif // _WIN32
