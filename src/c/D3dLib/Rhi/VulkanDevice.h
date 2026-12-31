////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

// Vulkan implementation of IGpuDevice (Linux).
//
// This header is plain C++: every Vulkan handle lives behind the Impl pointer,
// which is defined in VulkanDevice.cpp (the only file in D3dLib that sees the
// Vulkan and shaderc headers). Nothing else should include this file: obtain a
// device through createDefaultGpuDevice() (IGpuDevice.h).
//
// The backend is only compiled in when CMake finds both the Vulkan loader and
// shaderc (see D3dLib's CMakeLists.txt, which then defines
// DIRECT5D_HAS_VULKAN); otherwise the platform falls back to NullDevice.
//
// The device needs Vulkan 1.1. It picks a discrete GPU over an integrated one,
// and either over a software rasterizer (Mesa's lavapipe), which is what makes
// it usable on a headless machine.
//
// Native window handles accepted by createSwapChain():
//  - null: an offscreen color target that is never presented
//  - anything else is refused: there is no window system integration yet
//
// Shader conventions (see the .glsl files in Shaders/):
//  - A file holds both stages and is compiled at run time to SPIR-V with
//    VERTEX_SHADER or FRAGMENT_SHADER defined, plus ENTRY_<entryPoint>.
//  - Vertex attributes are located by semantic: POSITION = 0, NORMAL = 1,
//    TEXCOORD = 2, COLOR0 = 3, COLOR1 = 4.
//  - Descriptor set 0: binding 0 holds the vertex constants, binding 1 the
//    pixel constants, and binding 2 is the array of combined image samplers
//    whose elements are the slot numbers given to
//    setPixelTexturesAndSamplers().

#pragma once

#include "Rhi/IGpuDevice.h"

#include <memory>

class VulkanDevice : public IGpuDevice
{
public:
	VulkanDevice();
	~VulkanDevice() override;

	VulkanDevice(const VulkanDevice&) = delete;
	VulkanDevice& operator=(const VulkanDevice&) = delete;

	bool initialize(std::string& errorOut) override;
	void flush() override;

	const char* backendName() const override { return "Vulkan"; }
	const char* shaderExtension() const override { return ".glsl"; }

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
	// All Vulkan state
	struct Impl;
	std::unique_ptr<Impl> impl;
};
