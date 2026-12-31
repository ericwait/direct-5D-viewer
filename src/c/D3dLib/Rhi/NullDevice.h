////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

// Stand-in IGpuDevice for platforms that have no GPU backend yet.
//
// initialize() always fails, so a renderer never gets as far as drawing with
// it; every other call is a harmless no-op that returns an empty handle. It
// lets D3dLib build, link and run its headless tests on such a platform.
// Obtain a device through createDefaultGpuDevice() (IGpuDevice.h).

#pragma once

#include "Rhi/IGpuDevice.h"

class NullDevice : public IGpuDevice
{
public:
	NullDevice() = default;
	~NullDevice() override = default;

	NullDevice(const NullDevice&) = delete;
	NullDevice& operator=(const NullDevice&) = delete;

	bool initialize(std::string& errorOut) override;
	void flush() override {}

	const char* backendName() const override { return "Null"; }
	const char* shaderExtension() const override { return ".null"; }

	GpuSwapChainHandle createSwapChain(void*, uint32_t, uint32_t, GpuTextureFormat) override { return GpuSwapChainHandle(); }
	bool resizeSwapChain(GpuSwapChainHandle, uint32_t, uint32_t) override { return false; }
	GpuRenderTargetHandle getSwapChainRenderTarget(GpuSwapChainHandle) override { return GpuRenderTargetHandle(); }
	void presentSwapChain(GpuSwapChainHandle, uint32_t) override {}
	void destroySwapChain(GpuSwapChainHandle) override {}

	GpuRenderTargetHandle createReadbackTarget(uint32_t, uint32_t, GpuTextureFormat) override { return GpuRenderTargetHandle(); }
	bool readbackRenderTarget(GpuRenderTargetHandle, std::vector<uint8_t>&) override { return false; }
	void destroyRenderTarget(GpuRenderTargetHandle) override {}

	GpuDepthTargetHandle createDepthTarget(uint32_t, uint32_t) override { return GpuDepthTargetHandle(); }
	void destroyDepthTarget(GpuDepthTargetHandle) override {}

	GpuBufferHandle createBuffer(GpuBufferUsage, GpuBufferAccess, size_t, const void*) override { return GpuBufferHandle(); }
	void updateBuffer(GpuBufferHandle, const void*, size_t) override {}
	bool updateDynamicBuffer(GpuBufferHandle, const void*, size_t) override { return false; }
	void destroyBuffer(GpuBufferHandle) override {}

	GpuTextureHandle createTexture2D(uint32_t, uint32_t, GpuTextureFormat, const void*, uint32_t) override { return GpuTextureHandle(); }
	GpuTextureHandle createTexture3D(uint32_t, uint32_t, uint32_t, GpuTextureFormat, const void*, uint32_t, uint32_t) override { return GpuTextureHandle(); }
	void destroyTexture(GpuTextureHandle) override {}
	GpuSamplerHandle createSampler(GpuFilterMode) override { return GpuSamplerHandle(); }
	void destroySampler(GpuSamplerHandle) override {}

	GpuVertexShaderHandle compileVertexShader(const std::string& source, const std::string& entryPoint, const std::vector<GpuVertexAttribute>& layout, std::string& errorOut) override;
	void destroyVertexShader(GpuVertexShaderHandle) override {}
	GpuPixelShaderHandle compilePixelShader(const std::string& source, const std::string& entryPoint, std::string& errorOut) override;
	void destroyPixelShader(GpuPixelShaderHandle) override {}
	GpuRasterStateHandle getRasterizerState(bool, GpuCullMode) override { return GpuRasterStateHandle(); }
	GpuDepthStateHandle getDepthStencilState(bool) override { return GpuDepthStateHandle(); }

	void setViewport(const GpuViewport&) override {}
	void setRenderTargets(GpuRenderTargetHandle, GpuDepthTargetHandle) override {}
	void clearRenderTarget(GpuRenderTargetHandle, float, float, float, float) override {}
	void clearDepthTarget(GpuDepthTargetHandle, float) override {}
	void setVertexShader(GpuVertexShaderHandle, GpuBufferHandle) override {}
	void setPixelShader(GpuPixelShaderHandle) override {}
	void setPixelConstantBuffer(GpuBufferHandle) override {}
	void setPixelTexturesAndSamplers(uint32_t, const GpuTextureHandle*, const GpuSamplerHandle*, uint32_t) override {}
	void setRasterizerState(GpuRasterStateHandle) override {}
	void setDepthStencilState(GpuDepthStateHandle) override {}
	void setGeometry(GpuBufferHandle, uint32_t, GpuBufferHandle) override {}
	void drawIndexed(uint32_t) override {}
};
