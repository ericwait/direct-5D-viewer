////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

// Metal implementation of IGpuDevice (macOS).
//
// This header is plain C++: every Objective-C / Metal object lives behind the
// Impl pointer, which is defined in MetalDevice.mm (the only file in D3dLib
// that sees the Metal, QuartzCore and Foundation headers). Nothing else should
// include this file: obtain a device through createDefaultGpuDevice()
// (IGpuDevice.h).
//
// Native window handles accepted by createSwapChain():
//  - null:            an offscreen color target that is never presented
//  - a CAMetalLayer*: drawn into and presented directly
//  - an NSView*:      whose layer must already be a CAMetalLayer
//
// Shader conventions (see the .metal files in Shaders/):
//  - Vertex attributes are numbered by semantic: POSITION = 0, NORMAL = 1,
//    TEXCOORD = 2, COLOR0 = 3, COLOR1 = 4.
//  - Vertex stage: buffer(0) holds the vertex constants and buffer(1) the
//    interleaved vertex stream.
//  - Fragment stage: buffer(1) holds the pixel constants; textures and samplers
//    use the slot numbers given to setPixelTexturesAndSamplers().

#pragma once

#ifdef __APPLE__

#include "Rhi/IGpuDevice.h"

#include <memory>

class MetalDevice : public IGpuDevice
{
public:
	MetalDevice();
	~MetalDevice() override;

	MetalDevice(const MetalDevice&) = delete;
	MetalDevice& operator=(const MetalDevice&) = delete;

	bool initialize(std::string& errorOut) override;
	void flush() override;

	const char* backendName() const override { return "Metal"; }
	const char* shaderExtension() const override { return ".metal"; }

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
	// All Metal state (Objective-C objects under ARC)
	struct Impl;
	std::unique_ptr<Impl> impl;
};

#endif // __APPLE__
