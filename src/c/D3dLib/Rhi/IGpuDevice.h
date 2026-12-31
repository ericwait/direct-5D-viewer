////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

// The thin render hardware interface (RHI) the renderer draws through. It is
// the only way D3dLib reaches a GPU, so this header must never include an OS or
// graphics API header.
//
// Conventions:
//  - create*/compile* return an empty handle on failure.
//  - destroy* and the set*/clear* commands ignore empty or unknown handles;
//    binding an empty handle unbinds that slot.
//  - A device is used from a single thread (the render thread).
//  - Destroying the device releases every resource it still owns.

#pragma once

#include "Rhi/GpuTypes.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class IGpuDevice
{
public:
	virtual ~IGpuDevice() = default;

	// Lifecycle ///////////////////////////////////////////////////////////////

	// Creates the underlying device with alpha blending enabled. On failure
	// errorOut describes why.
	virtual bool initialize(std::string& errorOut) = 0;

	// Unbinds all pipeline state and submits any queued commands
	virtual void flush() = 0;

	// Backend metadata ////////////////////////////////////////////////////////

	// Human-readable name of the graphics API behind this device
	virtual const char* backendName() const = 0;

	// File extension (with the dot) of the shader sources this device compiles.
	// The renderer loads "<name><extension>" from its Shaders directory.
	virtual const char* shaderExtension() const { return ".hlsl"; }

	// Swap chains /////////////////////////////////////////////////////////////

	// nativeWindowHandle is the platform's opaque window handle; null requests a
	// windowless swap chain that renders offscreen (headless), which every real
	// backend supports.
	virtual GpuSwapChainHandle createSwapChain(void* nativeWindowHandle, uint32_t width, uint32_t height, GpuTextureFormat format) = 0;
	virtual bool resizeSwapChain(GpuSwapChainHandle sc, uint32_t width, uint32_t height) = 0;

	// The back-buffer target is owned by the swap chain: its handle stays valid
	// across resizes and is destroyed together with the swap chain.
	virtual GpuRenderTargetHandle getSwapChainRenderTarget(GpuSwapChainHandle sc) = 0;
	virtual void presentSwapChain(GpuSwapChainHandle sc, uint32_t syncInterval) = 0;
	virtual void destroySwapChain(GpuSwapChainHandle sc) = 0;

	// Offscreen readback render targets ///////////////////////////////////////

	virtual GpuRenderTargetHandle createReadbackTarget(uint32_t width, uint32_t height, GpuTextureFormat format) = 0;

	// Copies the target's pixels to outPixels as tightly packed rows (top row
	// first, width * height * bytes-per-pixel bytes).
	virtual bool readbackRenderTarget(GpuRenderTargetHandle rt, std::vector<uint8_t>& outPixels) = 0;
	virtual void destroyRenderTarget(GpuRenderTargetHandle rt) = 0;

	// Depth targets ///////////////////////////////////////////////////////////

	virtual GpuDepthTargetHandle createDepthTarget(uint32_t width, uint32_t height) = 0;
	virtual void destroyDepthTarget(GpuDepthTargetHandle dt) = 0;

	// Buffers /////////////////////////////////////////////////////////////////

	// initData may be null except for Immutable buffers. Index buffers hold
	// 32-bit indices.
	virtual GpuBufferHandle createBuffer(GpuBufferUsage usage, GpuBufferAccess access, size_t byteSize, const void* initData) = 0;

	// Replaces the whole contents of a Default buffer
	virtual void updateBuffer(GpuBufferHandle buf, const void* data, size_t byteSize) = 0;

	// Discards the contents of a DynamicWrite buffer and writes byteSize bytes
	// from its start
	virtual bool updateDynamicBuffer(GpuBufferHandle buf, const void* data, size_t byteSize) = 0;
	virtual void destroyBuffer(GpuBufferHandle buf) = 0;

	// Textures and samplers ///////////////////////////////////////////////////

	// rowPitch / slicePitch are the byte strides of initData
	virtual GpuTextureHandle createTexture2D(uint32_t width, uint32_t height, GpuTextureFormat format, const void* initData, uint32_t rowPitch) = 0;
	virtual GpuTextureHandle createTexture3D(uint32_t width, uint32_t height, uint32_t depth, GpuTextureFormat format, const void* initData, uint32_t rowPitch, uint32_t slicePitch) = 0;
	virtual void destroyTexture(GpuTextureHandle tex) = 0;

	// Samplers clamp to a transparent black border
	virtual GpuSamplerHandle createSampler(GpuFilterMode filter) = 0;
	virtual void destroySampler(GpuSamplerHandle smp) = 0;

	// Shaders and pipeline states /////////////////////////////////////////////

	// On failure errorOut receives the compiler's diagnostics
	virtual GpuVertexShaderHandle compileVertexShader(const std::string& source, const std::string& entryPoint, const std::vector<GpuVertexAttribute>& layout, std::string& errorOut) = 0;
	virtual void destroyVertexShader(GpuVertexShaderHandle vs) = 0;
	virtual GpuPixelShaderHandle compilePixelShader(const std::string& source, const std::string& entryPoint, std::string& errorOut) = 0;
	virtual void destroyPixelShader(GpuPixelShaderHandle ps) = 0;

	// Pipeline states are cached and owned by the device: the same arguments
	// always return the same handle, and there is nothing to destroy.
	virtual GpuRasterStateHandle getRasterizerState(bool wireframe, GpuCullMode cullMode) = 0;
	virtual GpuDepthStateHandle getDepthStencilState(bool depthTest) = 0;

	// Commands / draw /////////////////////////////////////////////////////////

	virtual void setViewport(const GpuViewport& vp) = 0;
	virtual void setRenderTargets(GpuRenderTargetHandle rt, GpuDepthTargetHandle dt) = 0;
	virtual void clearRenderTarget(GpuRenderTargetHandle rt, float r, float g, float b, float a) = 0;
	virtual void clearDepthTarget(GpuDepthTargetHandle dt, float depth) = 0;

	// Binds the shader, its vertex layout and its constant buffer (slot 0), and
	// selects triangle-list topology
	virtual void setVertexShader(GpuVertexShaderHandle vs, GpuBufferHandle vsConstBuffer) = 0;
	virtual void setPixelShader(GpuPixelShaderHandle ps) = 0;

	// Pixel shader constants live in slot 1
	virtual void setPixelConstantBuffer(GpuBufferHandle psConstBuffer) = 0;
	virtual void setPixelTexturesAndSamplers(uint32_t startSlot, const GpuTextureHandle* textures, const GpuSamplerHandle* samplers, uint32_t count) = 0;
	virtual void setRasterizerState(GpuRasterStateHandle state) = 0;
	virtual void setDepthStencilState(GpuDepthStateHandle state) = 0;
	virtual void setGeometry(GpuBufferHandle vb, uint32_t stride, GpuBufferHandle ib) = 0;
	virtual void drawIndexed(uint32_t indexCount) = 0;
};

// Creates the platform's default device (uninitialized). A platform without a
// GPU backend returns a device whose initialize() fails (see Rhi/NullDevice.h).
std::unique_ptr<IGpuDevice> createDefaultGpuDevice();
