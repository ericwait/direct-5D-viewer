////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

// Tests for the render hardware interface (Rhi/IGpuDevice.h) and for everything
// in D3d/ that draws through it.
//
// The renderer is handed a MockGpuDevice, so nothing here creates a window, a
// swap chain, or a real GPU device. The mock records every resource it is asked
// to create and every command it is given, which lets the tests check both what
// the renderer draws and that it gives back every handle it took.

#include "TestFramework.h"

#include "D3d/Camera.h"
#include "D3d/Material.h"
#include "D3d/MaterialParams.h"
#include "D3d/MeshPrimitive.h"
#include "D3d/Renderer.h"
#include "D3d/SceneNode.h"
#include "D3d/Texture.h"
#include "D3d/VertexLayouts.h"
#include "D3d/VolumeInfo.h"
#include "Global/ViewerContext.h"
#include "Rhi/GpuTypes.h"
#include "Rhi/IGpuDevice.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

// Handles are plain values that can never be confused with one another
static_assert(std::is_trivially_copyable<GpuBufferHandle>::value, "handles must be plain values");
static_assert(sizeof(GpuBufferHandle) == sizeof(uint32_t), "a handle is just its id");
static_assert(!std::is_convertible<GpuBufferHandle, GpuTextureHandle>::value, "handle types must be distinct");
static_assert(!std::is_convertible<GpuVertexShaderHandle, GpuPixelShaderHandle>::value, "handle types must be distinct");
static_assert(!std::is_convertible<GpuBufferHandle, bool>::value, "handles must not convert to bool implicitly");
static_assert(std::is_abstract<IGpuDevice>::value, "IGpuDevice is an interface");

namespace
{
	//////////////////////////////////////////////////////////////////////////
	// Mock device
	//////////////////////////////////////////////////////////////////////////

	struct MockBuffer
	{
		GpuBufferUsage usage = GpuBufferUsage::Vertex;
		GpuBufferAccess access = GpuBufferAccess::Default;
		std::vector<uint8_t> data;
		int updates = 0;
		int dynamicUpdates = 0;
		size_t lastDynamicSize = 0;
	};

	struct MockTexture
	{
		uint32_t width = 0;
		uint32_t height = 0;
		uint32_t depth = 0;		// 0 for a 2D texture
		GpuTextureFormat format = GpuTextureFormat::R8Unorm;
		uint32_t rowPitch = 0;
		uint32_t slicePitch = 0;
		std::vector<uint8_t> data;
	};

	struct MockRenderTarget
	{
		uint32_t width = 0;
		uint32_t height = 0;
		GpuTextureFormat format = GpuTextureFormat::RGBA8Unorm;
		bool readback = false;
		bool ownedBySwapChain = false;
	};

	struct MockDepthTarget
	{
		uint32_t width = 0;
		uint32_t height = 0;
	};

	struct MockSwapChain
	{
		void* window = nullptr;
		uint32_t width = 0;
		uint32_t height = 0;
		GpuTextureFormat format = GpuTextureFormat::BGRA8Unorm;
		GpuRenderTargetHandle renderTarget;
	};

	struct MockShader
	{
		std::string entryPoint;
		std::string source;
		std::vector<GpuVertexAttribute> layout;
	};

	struct MockRasterState
	{
		bool wireframe = false;
		GpuCullMode cullMode = GpuCullMode::None;
	};

	// Everything that was bound when a draw call was issued
	struct DrawRecord
	{
		uint32_t indexCount = 0;

		GpuVertexShaderHandle vertexShader;
		GpuPixelShaderHandle pixelShader;
		std::string vertexEntry;
		std::string pixelEntry;

		GpuBufferHandle vertexBuffer;
		GpuBufferHandle indexBuffer;
		uint32_t stride = 0;

		GpuRasterStateHandle rasterState;
		GpuDepthStateHandle depthState;

		GpuRenderTargetHandle renderTarget;
		GpuDepthTargetHandle depthTarget;

		std::vector<GpuTextureHandle> textures;
		std::vector<GpuSamplerHandle> samplers;

		// Constant buffer contents at the time of the draw
		GpuBufferHandle pixelConstBuffer;
		std::vector<uint8_t> vertexConsts;
		std::vector<uint8_t> pixelConsts;
	};

	// Shared between a test and the mock device it hands to the renderer, so the
	// test can still look at what happened after the renderer destroyed the device.
	struct MockState
	{
		// Failure injection
		bool failInitialize = false;
		bool failReadback = false;
		std::set<std::string> failVertexEntries;
		std::set<std::string> failPixelEntries;

		// Live resources
		std::map<uint32_t, MockBuffer> buffers;
		std::map<uint32_t, MockTexture> textures;
		std::map<uint32_t, GpuFilterMode> samplers;
		std::map<uint32_t, MockRenderTarget> renderTargets;
		std::map<uint32_t, MockDepthTarget> depthTargets;
		std::map<uint32_t, MockSwapChain> swapChains;
		std::map<uint32_t, MockShader> vertexShaders;
		std::map<uint32_t, MockShader> pixelShaders;

		// Device-owned pipeline states (never destroyed by the client)
		std::map<uint32_t, MockRasterState> rasterStates;
		std::map<uint32_t, bool> depthStates;

		// Lifetime totals
		int buffersCreated = 0;
		int texturesCreated = 0;
		int samplersCreated = 0;
		int renderTargetsCreated = 0;
		int depthTargetsCreated = 0;
		int swapChainsCreated = 0;
		int vertexShadersCreated = 0;
		int pixelShadersCreated = 0;
		int destroyCalls = 0;

		// Destroying something that is not alive (double free, wrong device, ...)
		int badDestroys = 0;
		// Commands that named a handle that is not alive
		int badHandleUses = 0;

		int initializeCalls = 0;
		int flushCalls = 0;
		int vertexCompileAttempts = 0;
		int pixelCompileAttempts = 0;
		int presentCalls = 0;
		uint32_t lastSyncInterval = 99;
		int resizeSwapChainCalls = 0;
		int readbackCalls = 0;

		struct ColorClear
		{
			GpuRenderTargetHandle target;
			float color[4];
		};
		std::vector<ColorClear> colorClears;

		struct DepthClear
		{
			GpuDepthTargetHandle target;
			float depth;
		};
		std::vector<DepthClear> depthClears;

		int viewportCalls = 0;
		GpuViewport viewport = {};

		// Currently bound pipeline
		GpuRenderTargetHandle boundRenderTarget;
		GpuDepthTargetHandle boundDepthTarget;
		GpuVertexShaderHandle boundVertexShader;
		GpuBufferHandle boundVertexConsts;
		GpuPixelShaderHandle boundPixelShader;
		GpuBufferHandle boundPixelConsts;
		std::map<uint32_t, GpuTextureHandle> boundTextures;
		std::map<uint32_t, GpuSamplerHandle> boundSamplers;
		GpuRasterStateHandle boundRasterState;
		GpuDepthStateHandle boundDepthState;
		GpuBufferHandle boundVertexBuffer;
		GpuBufferHandle boundIndexBuffer;
		uint32_t boundStride = 0;

		std::vector<DrawRecord> draws;

		// Set by the device's destructor
		bool deviceDestroyed = false;
		size_t liveAtDeviceDestruction = 0;

		size_t liveHandles() const
		{
			return buffers.size() + textures.size() + samplers.size() + renderTargets.size() + depthTargets.size()
				+ swapChains.size() + vertexShaders.size() + pixelShaders.size();
		}

		int resourcesCreated() const
		{
			return buffersCreated + texturesCreated + samplersCreated + renderTargetsCreated + depthTargetsCreated
				+ swapChainsCreated + vertexShadersCreated + pixelShadersCreated;
		}

		const DrawRecord* findDraw(const std::string& vertexEntry) const
		{
			for ( const DrawRecord& draw : draws )
			{
				if ( draw.vertexEntry == vertexEntry )
					return &draw;
			}

			return nullptr;
		}

		size_t countBuffers(GpuBufferUsage usage) const
		{
			size_t count = 0;
			for ( const auto& it : buffers )
				count += (it.second.usage == usage) ? 1 : 0;

			return count;
		}
	};

	class MockGpuDevice : public IGpuDevice
	{
	public:
		explicit MockGpuDevice(std::shared_ptr<MockState> stateIn)
			: state(std::move(stateIn))
		{}

		~MockGpuDevice() override
		{
			state->liveAtDeviceDestruction = state->liveHandles();
			state->deviceDestroyed = true;
		}

		const char* backendName() const override { return "Mock"; }

		bool initialize(std::string& errorOut) override
		{
			++state->initializeCalls;
			if ( state->failInitialize )
			{
				errorOut = "mock device refused to start";
				return false;
			}

			return true;
		}

		void flush() override
		{
			++state->flushCalls;

			state->boundRenderTarget = GpuRenderTargetHandle();
			state->boundDepthTarget = GpuDepthTargetHandle();
			state->boundVertexShader = GpuVertexShaderHandle();
			state->boundVertexConsts = GpuBufferHandle();
			state->boundPixelShader = GpuPixelShaderHandle();
			state->boundPixelConsts = GpuBufferHandle();
			state->boundTextures.clear();
			state->boundSamplers.clear();
			state->boundRasterState = GpuRasterStateHandle();
			state->boundDepthState = GpuDepthStateHandle();
			state->boundVertexBuffer = GpuBufferHandle();
			state->boundIndexBuffer = GpuBufferHandle();
		}

		GpuSwapChainHandle createSwapChain(void* nativeWindowHandle, uint32_t width, uint32_t height, GpuTextureFormat format) override
		{
			MockRenderTarget target;
			target.width = width;
			target.height = height;
			target.format = format;
			target.ownedBySwapChain = true;

			MockSwapChain swapChain;
			swapChain.window = nativeWindowHandle;
			swapChain.width = width;
			swapChain.height = height;
			swapChain.format = format;
			swapChain.renderTarget.id = newId();

			state->renderTargets[swapChain.renderTarget.id] = target;
			++state->renderTargetsCreated;

			GpuSwapChainHandle handle;
			handle.id = newId();
			state->swapChains[handle.id] = swapChain;
			++state->swapChainsCreated;

			return handle;
		}

		bool resizeSwapChain(GpuSwapChainHandle sc, uint32_t width, uint32_t height) override
		{
			auto it = state->swapChains.find(sc.id);
			if ( it == state->swapChains.end() )
			{
				++state->badHandleUses;
				return false;
			}

			++state->resizeSwapChainCalls;
			it->second.width = width;
			it->second.height = height;

			MockRenderTarget& target = state->renderTargets[it->second.renderTarget.id];
			target.width = width;
			target.height = height;

			return true;
		}

		GpuRenderTargetHandle getSwapChainRenderTarget(GpuSwapChainHandle sc) override
		{
			auto it = state->swapChains.find(sc.id);
			if ( it == state->swapChains.end() )
				return GpuRenderTargetHandle();

			return it->second.renderTarget;
		}

		void presentSwapChain(GpuSwapChainHandle sc, uint32_t syncInterval) override
		{
			if ( state->swapChains.count(sc.id) == 0 )
			{
				++state->badHandleUses;
				return;
			}

			++state->presentCalls;
			state->lastSyncInterval = syncInterval;
		}

		void destroySwapChain(GpuSwapChainHandle sc) override
		{
			++state->destroyCalls;

			auto it = state->swapChains.find(sc.id);
			if ( it == state->swapChains.end() )
			{
				++state->badDestroys;
				return;
			}

			state->renderTargets.erase(it->second.renderTarget.id);
			state->swapChains.erase(it);
		}

		GpuRenderTargetHandle createReadbackTarget(uint32_t width, uint32_t height, GpuTextureFormat format) override
		{
			MockRenderTarget target;
			target.width = width;
			target.height = height;
			target.format = format;
			target.readback = true;

			GpuRenderTargetHandle handle;
			handle.id = newId();
			state->renderTargets[handle.id] = target;
			++state->renderTargetsCreated;

			return handle;
		}

		bool readbackRenderTarget(GpuRenderTargetHandle rt, std::vector<uint8_t>& outPixels) override
		{
			auto it = state->renderTargets.find(rt.id);
			if ( it == state->renderTargets.end() || !it->second.readback )
			{
				++state->badHandleUses;
				return false;
			}

			++state->readbackCalls;
			if ( state->failReadback )
				return false;

			// A recognizable image: (x, y, 0x40) with a zero alpha channel
			const MockRenderTarget& target = it->second;
			outPixels.resize(size_t(4) * target.width * target.height);
			for ( uint32_t y = 0; y < target.height; ++y )
			{
				for ( uint32_t x = 0; x < target.width; ++x )
				{
					uint8_t* pixel = outPixels.data() + size_t(4) * (size_t(y) * target.width + x);
					pixel[0] = uint8_t(x);
					pixel[1] = uint8_t(y);
					pixel[2] = 0x40;
					pixel[3] = 0x00;
				}
			}

			return true;
		}

		void destroyRenderTarget(GpuRenderTargetHandle rt) override
		{
			++state->destroyCalls;

			auto it = state->renderTargets.find(rt.id);
			if ( it == state->renderTargets.end() || it->second.ownedBySwapChain )
			{
				++state->badDestroys;
				return;
			}

			state->renderTargets.erase(it);
		}

		GpuDepthTargetHandle createDepthTarget(uint32_t width, uint32_t height) override
		{
			MockDepthTarget target;
			target.width = width;
			target.height = height;

			GpuDepthTargetHandle handle;
			handle.id = newId();
			state->depthTargets[handle.id] = target;
			++state->depthTargetsCreated;

			return handle;
		}

		void destroyDepthTarget(GpuDepthTargetHandle dt) override
		{
			++state->destroyCalls;
			if ( state->depthTargets.erase(dt.id) == 0 )
				++state->badDestroys;
		}

		GpuBufferHandle createBuffer(GpuBufferUsage usage, GpuBufferAccess access, size_t byteSize, const void* initData) override
		{
			if ( byteSize == 0 )
				return GpuBufferHandle();

			if ( access == GpuBufferAccess::Immutable && initData == nullptr )
				return GpuBufferHandle();

			MockBuffer buffer;
			buffer.usage = usage;
			buffer.access = access;
			buffer.data.assign(byteSize, 0);
			if ( initData != nullptr )
				std::memcpy(buffer.data.data(), initData, byteSize);

			GpuBufferHandle handle;
			handle.id = newId();
			state->buffers[handle.id] = std::move(buffer);
			++state->buffersCreated;

			return handle;
		}

		void updateBuffer(GpuBufferHandle buf, const void* data, size_t byteSize) override
		{
			auto it = state->buffers.find(buf.id);
			if ( it == state->buffers.end() || it->second.access != GpuBufferAccess::Default )
			{
				++state->badHandleUses;
				return;
			}

			MockBuffer& buffer = it->second;
			std::memcpy(buffer.data.data(), data, (std::min)(byteSize, buffer.data.size()));
			++buffer.updates;
		}

		bool updateDynamicBuffer(GpuBufferHandle buf, const void* data, size_t byteSize) override
		{
			auto it = state->buffers.find(buf.id);
			if ( it == state->buffers.end() || it->second.access != GpuBufferAccess::DynamicWrite || byteSize > it->second.data.size() )
			{
				++state->badHandleUses;
				return false;
			}

			MockBuffer& buffer = it->second;
			std::memcpy(buffer.data.data(), data, byteSize);
			++buffer.dynamicUpdates;
			buffer.lastDynamicSize = byteSize;

			return true;
		}

		void destroyBuffer(GpuBufferHandle buf) override
		{
			++state->destroyCalls;
			if ( state->buffers.erase(buf.id) == 0 )
				++state->badDestroys;
		}

		GpuTextureHandle createTexture2D(uint32_t width, uint32_t height, GpuTextureFormat format, const void* initData, uint32_t rowPitch) override
		{
			return addTexture(width, height, 0, format, initData, rowPitch, 0);
		}

		GpuTextureHandle createTexture3D(uint32_t width, uint32_t height, uint32_t depth, GpuTextureFormat format, const void* initData, uint32_t rowPitch, uint32_t slicePitch) override
		{
			return addTexture(width, height, depth, format, initData, rowPitch, slicePitch);
		}

		void destroyTexture(GpuTextureHandle tex) override
		{
			++state->destroyCalls;
			if ( state->textures.erase(tex.id) == 0 )
				++state->badDestroys;
		}

		GpuSamplerHandle createSampler(GpuFilterMode filter) override
		{
			GpuSamplerHandle handle;
			handle.id = newId();
			state->samplers[handle.id] = filter;
			++state->samplersCreated;

			return handle;
		}

		void destroySampler(GpuSamplerHandle smp) override
		{
			++state->destroyCalls;
			if ( state->samplers.erase(smp.id) == 0 )
				++state->badDestroys;
		}

		GpuVertexShaderHandle compileVertexShader(const std::string& source, const std::string& entryPoint, const std::vector<GpuVertexAttribute>& layout, std::string& errorOut) override
		{
			++state->vertexCompileAttempts;
			if ( state->failVertexEntries.count(entryPoint) > 0 )
			{
				errorOut = "mock error: cannot compile " + entryPoint;
				return GpuVertexShaderHandle();
			}

			MockShader shader;
			shader.entryPoint = entryPoint;
			shader.source = source;
			shader.layout = layout;

			GpuVertexShaderHandle handle;
			handle.id = newId();
			state->vertexShaders[handle.id] = shader;
			++state->vertexShadersCreated;

			return handle;
		}

		void destroyVertexShader(GpuVertexShaderHandle vs) override
		{
			++state->destroyCalls;
			if ( state->vertexShaders.erase(vs.id) == 0 )
				++state->badDestroys;
		}

		GpuPixelShaderHandle compilePixelShader(const std::string& source, const std::string& entryPoint, std::string& errorOut) override
		{
			++state->pixelCompileAttempts;
			if ( state->failPixelEntries.count(entryPoint) > 0 )
			{
				errorOut = "mock error: cannot compile " + entryPoint;
				return GpuPixelShaderHandle();
			}

			MockShader shader;
			shader.entryPoint = entryPoint;
			shader.source = source;

			GpuPixelShaderHandle handle;
			handle.id = newId();
			state->pixelShaders[handle.id] = shader;
			++state->pixelShadersCreated;

			return handle;
		}

		void destroyPixelShader(GpuPixelShaderHandle ps) override
		{
			++state->destroyCalls;
			if ( state->pixelShaders.erase(ps.id) == 0 )
				++state->badDestroys;
		}

		GpuRasterStateHandle getRasterizerState(bool wireframe, GpuCullMode cullMode) override
		{
			GpuRasterStateHandle handle;
			for ( const auto& it : state->rasterStates )
			{
				if ( it.second.wireframe == wireframe && it.second.cullMode == cullMode )
				{
					handle.id = it.first;
					return handle;
				}
			}

			MockRasterState rasterState;
			rasterState.wireframe = wireframe;
			rasterState.cullMode = cullMode;

			handle.id = newId();
			state->rasterStates[handle.id] = rasterState;

			return handle;
		}

		GpuDepthStateHandle getDepthStencilState(bool depthTest) override
		{
			GpuDepthStateHandle handle;
			for ( const auto& it : state->depthStates )
			{
				if ( it.second == depthTest )
				{
					handle.id = it.first;
					return handle;
				}
			}

			handle.id = newId();
			state->depthStates[handle.id] = depthTest;

			return handle;
		}

		void setViewport(const GpuViewport& vp) override
		{
			++state->viewportCalls;
			state->viewport = vp;
		}

		void setRenderTargets(GpuRenderTargetHandle rt, GpuDepthTargetHandle dt) override
		{
			if ( (rt && state->renderTargets.count(rt.id) == 0) || (dt && state->depthTargets.count(dt.id) == 0) )
				++state->badHandleUses;

			state->boundRenderTarget = rt;
			state->boundDepthTarget = dt;
		}

		void clearRenderTarget(GpuRenderTargetHandle rt, float r, float g, float b, float a) override
		{
			if ( state->renderTargets.count(rt.id) == 0 )
			{
				++state->badHandleUses;
				return;
			}

			state->colorClears.push_back(MockState::ColorClear{rt, {r, g, b, a}});
		}

		void clearDepthTarget(GpuDepthTargetHandle dt, float depth) override
		{
			if ( state->depthTargets.count(dt.id) == 0 )
			{
				++state->badHandleUses;
				return;
			}

			state->depthClears.push_back(MockState::DepthClear{dt, depth});
		}

		void setVertexShader(GpuVertexShaderHandle vs, GpuBufferHandle vsConstBuffer) override
		{
			if ( (vs && state->vertexShaders.count(vs.id) == 0) || (vsConstBuffer && state->buffers.count(vsConstBuffer.id) == 0) )
				++state->badHandleUses;

			state->boundVertexShader = vs;
			state->boundVertexConsts = vsConstBuffer;
		}

		void setPixelShader(GpuPixelShaderHandle ps) override
		{
			if ( ps && state->pixelShaders.count(ps.id) == 0 )
				++state->badHandleUses;

			state->boundPixelShader = ps;
		}

		void setPixelConstantBuffer(GpuBufferHandle psConstBuffer) override
		{
			if ( psConstBuffer && state->buffers.count(psConstBuffer.id) == 0 )
				++state->badHandleUses;

			state->boundPixelConsts = psConstBuffer;
		}

		void setPixelTexturesAndSamplers(uint32_t startSlot, const GpuTextureHandle* textures, const GpuSamplerHandle* samplers, uint32_t count) override
		{
			for ( uint32_t i = 0; i < count; ++i )
			{
				if ( (textures[i] && state->textures.count(textures[i].id) == 0) || (samplers[i] && state->samplers.count(samplers[i].id) == 0) )
					++state->badHandleUses;

				state->boundTextures[startSlot + i] = textures[i];
				state->boundSamplers[startSlot + i] = samplers[i];
			}
		}

		void setRasterizerState(GpuRasterStateHandle rasterState) override
		{
			if ( rasterState && state->rasterStates.count(rasterState.id) == 0 )
				++state->badHandleUses;

			state->boundRasterState = rasterState;
		}

		void setDepthStencilState(GpuDepthStateHandle depthState) override
		{
			if ( depthState && state->depthStates.count(depthState.id) == 0 )
				++state->badHandleUses;

			state->boundDepthState = depthState;
		}

		void setGeometry(GpuBufferHandle vb, uint32_t stride, GpuBufferHandle ib) override
		{
			if ( state->buffers.count(vb.id) == 0 || state->buffers.count(ib.id) == 0 )
				++state->badHandleUses;

			state->boundVertexBuffer = vb;
			state->boundIndexBuffer = ib;
			state->boundStride = stride;
		}

		void drawIndexed(uint32_t indexCount) override
		{
			DrawRecord draw;
			draw.indexCount = indexCount;

			draw.vertexShader = state->boundVertexShader;
			draw.pixelShader = state->boundPixelShader;

			auto vsIt = state->vertexShaders.find(draw.vertexShader.id);
			if ( vsIt != state->vertexShaders.end() )
				draw.vertexEntry = vsIt->second.entryPoint;

			auto psIt = state->pixelShaders.find(draw.pixelShader.id);
			if ( psIt != state->pixelShaders.end() )
				draw.pixelEntry = psIt->second.entryPoint;

			draw.vertexBuffer = state->boundVertexBuffer;
			draw.indexBuffer = state->boundIndexBuffer;
			draw.stride = state->boundStride;

			draw.rasterState = state->boundRasterState;
			draw.depthState = state->boundDepthState;
			draw.renderTarget = state->boundRenderTarget;
			draw.depthTarget = state->boundDepthTarget;

			for ( const auto& it : state->boundTextures )
				draw.textures.push_back(it.second);

			for ( const auto& it : state->boundSamplers )
				draw.samplers.push_back(it.second);

			draw.pixelConstBuffer = state->boundPixelConsts;

			auto vcIt = state->buffers.find(state->boundVertexConsts.id);
			if ( vcIt != state->buffers.end() )
				draw.vertexConsts = vcIt->second.data;

			auto pcIt = state->buffers.find(state->boundPixelConsts.id);
			if ( pcIt != state->buffers.end() )
				draw.pixelConsts = pcIt->second.data;

			state->draws.push_back(std::move(draw));
		}

	private:
		uint32_t newId() { return nextId++; }

		GpuTextureHandle addTexture(uint32_t width, uint32_t height, uint32_t depth, GpuTextureFormat format, const void* initData, uint32_t rowPitch, uint32_t slicePitch)
		{
			MockTexture texture;
			texture.width = width;
			texture.height = height;
			texture.depth = depth;
			texture.format = format;
			texture.rowPitch = rowPitch;
			texture.slicePitch = slicePitch;

			if ( initData != nullptr )
			{
				const size_t rows = (depth > 0) ? size_t(height) * depth : height;
				const uint8_t* bytes = static_cast<const uint8_t*>(initData);
				texture.data.assign(bytes, bytes + size_t(rowPitch) * rows);
			}

			GpuTextureHandle handle;
			handle.id = newId();
			state->textures[handle.id] = std::move(texture);
			++state->texturesCreated;

			return handle;
		}

		std::shared_ptr<MockState> state;
		uint32_t nextId = 1;
	};

	//////////////////////////////////////////////////////////////////////////
	// Fixtures and helpers
	//////////////////////////////////////////////////////////////////////////

	// A throw-away renderer root directory holding stand-in shader files. The
	// mock never compiles them, but the renderer reads and timestamps them.
	class ShaderDir
	{
	public:
		ShaderDir()
		{
			static std::atomic<int> counter(0);
			const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();

			root = std::filesystem::temp_directory_path()
				/ ("d3d_rhi_tests_" + std::to_string(stamp) + "_" + std::to_string(counter++));
			std::filesystem::create_directories(root / "Shaders");

			writeShader("Fallback", "// fallback shaders\n");
			writeShader("StaticColorShader", "// static color shaders\n");
			writeShader("TextShader", "// text shaders\n");
			writeShader("ViewAlignedVS", "// view aligned vertex shader\n");
			writeShader("ViewAlignedVolumePS", "Texture3D g_txDiffuse[$NUM_CHAN] : register( t0 );\n");
		}

		~ShaderDir()
		{
			std::error_code ec;
			std::filesystem::remove_all(root, ec);
		}

		ShaderDir(const ShaderDir&) = delete;
		ShaderDir& operator=(const ShaderDir&) = delete;

		std::string path() const { return root.string(); }

		std::filesystem::path shaderFile(const std::string& name) const { return root / "Shaders" / (name + ".hlsl"); }

		void writeShader(const std::string& name, const std::string& text) const
		{
			std::ofstream file(shaderFile(name), std::ios::binary | std::ios::trunc);
			file << text;
		}

		// Makes the file look edited since the renderer last compiled it
		void touchShader(const std::string& name) const
		{
			const std::filesystem::path file = shaderFile(name);
			std::filesystem::last_write_time(file, std::filesystem::last_write_time(file) + std::chrono::seconds(30));
		}

	private:
		std::filesystem::path root;
	};

	const Vec<int> testViewport(64, 48, 1);

	// Stands up an initialized renderer on a mock device, with no viewer context
	struct RendererFixture
	{
		ShaderDir shaders;
		std::shared_ptr<MockState> state = std::make_shared<MockState>();
		std::unique_ptr<Renderer> renderer;

		RendererFixture()
		{
			renderer = std::make_unique<Renderer>(nullptr, std::make_unique<MockGpuDevice>(state));
			if ( renderer->init(shaders.path(), testViewport) != 0 )
				throw std::runtime_error("mock renderer failed to initialize");
		}
	};

	// As above, but owned by a ViewerContext so the cameras exist and frames draw
	struct ViewerFixture
	{
		ShaderDir shaders;
		std::shared_ptr<MockState> state = std::make_shared<MockState>();
		ViewerContext ctx;

		ViewerFixture()
		{
			if ( ctx.initRenderResources(shaders.path(), testViewport, nullptr, std::make_unique<MockGpuDevice>(state)) != 0 )
				throw std::runtime_error("mock viewer failed to initialize");
		}

		Renderer* renderer() { return ctx.renderer.get(); }
	};

	// Every handle was returned before the device went away, exactly once
	void checkCleanShutdown(const MockState& state)
	{
		CHECK(state.deviceDestroyed);
		CHECK_EQ(state.liveAtDeviceDestruction, size_t(0));

		CHECK_EQ(state.buffers.size(), size_t(0));
		CHECK_EQ(state.textures.size(), size_t(0));
		CHECK_EQ(state.samplers.size(), size_t(0));
		CHECK_EQ(state.renderTargets.size(), size_t(0));
		CHECK_EQ(state.depthTargets.size(), size_t(0));
		CHECK_EQ(state.swapChains.size(), size_t(0));
		CHECK_EQ(state.vertexShaders.size(), size_t(0));
		CHECK_EQ(state.pixelShaders.size(), size_t(0));

		CHECK_EQ(state.badDestroys, 0);
		CHECK_EQ(state.badHandleUses, 0);
	}

	float floatAt(const std::vector<uint8_t>& bytes, size_t byteOffset)
	{
		float value = 0.0f;
		if ( byteOffset + sizeof(value) <= bytes.size() )
			std::memcpy(&value, bytes.data() + byteOffset, sizeof(value));
		else
			testfw::reportFailure(__FILE__, __LINE__, "floatAt() read past the end of a buffer");

		return value;
	}

	void checkFloat4(const std::vector<uint8_t>& bytes, size_t byteOffset, float x, float y, float z, float w)
	{
		CHECK_NEAR(floatAt(bytes, byteOffset + 0), x, 1e-6);
		CHECK_NEAR(floatAt(bytes, byteOffset + 4), y, 1e-6);
		CHECK_NEAR(floatAt(bytes, byteOffset + 8), z, 1e-6);
		CHECK_NEAR(floatAt(bytes, byteOffset + 12), w, 1e-6);
	}

	// One counter-clockwise triangle in the z = 0 plane
	const std::vector<Vec<float>> triVerts = {
		Vec<float>(0.0f, 0.0f, 0.0f),
		Vec<float>(1.0f, 0.0f, 0.0f),
		Vec<float>(0.0f, 1.0f, 0.0f)};
	const std::vector<Vec<float>> triNorms = {
		Vec<float>(0.0f, 0.0f, 1.0f),
		Vec<float>(0.0f, 0.0f, 1.0f),
		Vec<float>(0.0f, 0.0f, 1.0f)};
	const std::vector<Vec<uint32_t>> triFaces = {Vec<uint32_t>(0, 1, 2)};

	const size_t pncVertSize = 40;		// position 3 + normal 3 + color 4 floats
	const size_t ptccVertSize = 56;		// position 3 + uv 3 + color 4 + back color 4 floats
	const int numVertexLayouts = 9;

	// Adds a renderable triangle to the scene; the scene graph owns the node
	GraphicObjectNode* addTriangle(Renderer* renderer, int index, const Color& color, std::shared_ptr<PolygonMaterial>* materialOut = nullptr)
	{
		std::shared_ptr<MeshPrimitive> mesh = std::make_shared<StaticColorMesh>(renderer, triFaces, triVerts, triNorms, color);
		std::shared_ptr<PolygonMaterial> material = std::make_shared<PolygonMaterial>(renderer);

		GraphicObjectNode* node = new GraphicObjectNode(index, GraphicObjectTypes::Polygons, mesh, material);
		renderer->attachToRootScene(node, Renderer::Section::Main, 0);

		if ( materialOut != nullptr )
			*materialOut = material;

		return node;
	}
}

//////////////////////////////////////////////////////////////////////////
// Portable types
//////////////////////////////////////////////////////////////////////////

TEST_CASE(Rhi, HandlesAreEmptyByDefaultAndCompareById)
{
	GpuBufferHandle empty;
	CHECK(!empty);
	CHECK_EQ(empty.id, uint32_t(0));
	CHECK(empty == GpuBufferHandle());

	GpuBufferHandle a;
	a.id = 7;
	GpuBufferHandle b;
	b.id = 7;
	GpuBufferHandle c;
	c.id = 8;

	CHECK(bool(a));
	CHECK(a == b);
	CHECK(!(a != b));
	CHECK(a != c);
	CHECK(!(a == c));
	CHECK(a != empty);

	// Copies are independent values
	GpuBufferHandle copy = a;
	copy.id = 9;
	CHECK_EQ(a.id, uint32_t(7));

	CHECK(!GpuTextureHandle());
	CHECK(!GpuSamplerHandle());
	CHECK(!GpuRenderTargetHandle());
	CHECK(!GpuDepthTargetHandle());
	CHECK(!GpuSwapChainHandle());
	CHECK(!GpuVertexShaderHandle());
	CHECK(!GpuPixelShaderHandle());
	CHECK(!GpuRasterStateHandle());
	CHECK(!GpuDepthStateHandle());
}

TEST_CASE(Rhi, TextureFormatsReportTheirTexelSize)
{
	CHECK_EQ(gpuFormatBytesPerPixel(GpuTextureFormat::R8Unorm), uint32_t(1));
	CHECK_EQ(gpuFormatBytesPerPixel(GpuTextureFormat::R16Unorm), uint32_t(2));
	CHECK_EQ(gpuFormatBytesPerPixel(GpuTextureFormat::R32Float), uint32_t(4));
	CHECK_EQ(gpuFormatBytesPerPixel(GpuTextureFormat::RGBA8Unorm), uint32_t(4));
	CHECK_EQ(gpuFormatBytesPerPixel(GpuTextureFormat::BGRA8Unorm), uint32_t(4));
	CHECK_EQ(gpuFormatBytesPerPixel(GpuTextureFormat::D24UnormS8Uint), uint32_t(4));
}

TEST_CASE(Rhi, CullModesMatchTheMaterialEnum)
{
	// Material::CullMode is cast straight to GpuCullMode
	CHECK_EQ(int(GpuCullMode::None), int(Material::CullNone));
	CHECK_EQ(int(GpuCullMode::Front), int(Material::CullFront));
	CHECK_EQ(int(GpuCullMode::Back), int(Material::CullBack));
}

//////////////////////////////////////////////////////////////////////////
// Renderer lifetime
//////////////////////////////////////////////////////////////////////////

TEST_CASE(RendererRhi, ConstructionAloneTouchesNoDevice)
{
	std::shared_ptr<MockState> state = std::make_shared<MockState>();
	{
		Renderer renderer(nullptr, std::make_unique<MockGpuDevice>(state));
		CHECK(renderer.getDevice() != nullptr);
		CHECK_EQ(state->initializeCalls, 0);
		CHECK_EQ(state->resourcesCreated(), 0);
	}

	// Never initialized, so there is nothing to flush or free
	CHECK_EQ(state->flushCalls, 0);
	CHECK_EQ(state->destroyCalls, 0);
	checkCleanShutdown(*state);
}

TEST_CASE(RendererRhi, InitCreatesItsResourcesOnTheInjectedDevice)
{
	ShaderDir shaders;
	std::shared_ptr<MockState> state = std::make_shared<MockState>();

	MockGpuDevice* devicePtr = new MockGpuDevice(state);
	Renderer renderer(nullptr, std::unique_ptr<IGpuDevice>(devicePtr));
	CHECK(renderer.getDevice() == devicePtr);

	int fakeWindow = 0;
	REQUIRE(renderer.init(shaders.path(), Vec<int>(640, 480, 1), &fakeWindow) == 0);

	CHECK(renderer.getDevice() == devicePtr);
	CHECK_EQ(state->initializeCalls, 1);
	CHECK_EQ(renderer.getDllDir(), shaders.path());

	// One swap chain on the given window, with its back-buffer target
	REQUIRE(state->swapChains.size() == 1);
	const MockSwapChain& swapChain = state->swapChains.begin()->second;
	CHECK(swapChain.window == &fakeWindow);
	CHECK_EQ(swapChain.width, uint32_t(640));
	CHECK_EQ(swapChain.height, uint32_t(480));
	CHECK(swapChain.format == GpuTextureFormat::BGRA8Unorm);
	REQUIRE(state->renderTargets.count(swapChain.renderTarget.id) == 1);
	CHECK(state->renderTargets[swapChain.renderTarget.id].ownedBySwapChain);

	// Plus the offscreen capture target
	REQUIRE(state->renderTargets.size() == 2);
	int numReadback = 0;
	for ( const auto& it : state->renderTargets )
	{
		if ( !it.second.readback )
			continue;

		++numReadback;
		CHECK_EQ(it.second.width, uint32_t(640));
		CHECK_EQ(it.second.height, uint32_t(480));
		CHECK(it.second.format == GpuTextureFormat::RGBA8Unorm);
	}
	CHECK_EQ(numReadback, 1);

	// A depth target for each chain
	REQUIRE(state->depthTargets.size() == 2);
	for ( const auto& it : state->depthTargets )
	{
		CHECK_EQ(it.second.width, uint32_t(640));
		CHECK_EQ(it.second.height, uint32_t(480));
	}

	// The shared vertex shader constants, and the text overlay's quads
	REQUIRE(state->countBuffers(GpuBufferUsage::Constant) == 1);
	CHECK_EQ(state->countBuffers(GpuBufferUsage::Vertex), size_t(1));
	CHECK_EQ(state->countBuffers(GpuBufferUsage::Index), size_t(1));
	for ( const auto& it : state->buffers )
	{
		const MockBuffer& buffer = it.second;
		if ( buffer.usage == GpuBufferUsage::Constant )
		{
			CHECK_EQ(buffer.data.size(), sizeof(Renderer::VertexShaderConstBuffer));
			CHECK(buffer.access == GpuBufferAccess::Default);
		}
		else if ( buffer.usage == GpuBufferUsage::Vertex )
		{
			CHECK(buffer.access == GpuBufferAccess::DynamicWrite);
			CHECK(buffer.data.size() > 0);
			CHECK_EQ(buffer.data.size() % (4 * ptccVertSize), size_t(0));
		}
		else
		{
			CHECK(buffer.access == GpuBufferAccess::Immutable);
		}
	}

	// The font atlas: a single-channel 2D texture, point sampled
	REQUIRE(state->textures.size() == 1);
	const MockTexture& atlas = state->textures.begin()->second;
	CHECK(atlas.format == GpuTextureFormat::R8Unorm);
	CHECK_EQ(atlas.depth, uint32_t(0));
	CHECK(atlas.width > 0);
	CHECK(atlas.height > 0);
	CHECK_EQ(atlas.rowPitch, atlas.width);
	CHECK_EQ(atlas.data.size(), size_t(atlas.width) * atlas.height);
	REQUIRE(state->samplers.size() == 1);
	CHECK(state->samplers.begin()->second == GpuFilterMode::Nearest);

	// A fallback vertex shader per vertex layout plus the text shader, and
	// the fallback pixel shader plus the text shader
	CHECK_EQ(state->vertexShaders.size(), size_t(numVertexLayouts + 1));
	CHECK_EQ(state->pixelShaders.size(), size_t(2));

	std::set<std::string> vertexEntries;
	for ( const auto& it : state->vertexShaders )
		vertexEntries.insert(it.second.entryPoint);

	for ( const char* layoutName : {"P", "PN", "PT", "PNT", "PNC", "PTC", "PTCC", "PNTC", "PNTCC"} )
		CHECK(vertexEntries.count(std::string("FallbackVS_") + layoutName) == 1);
	CHECK(vertexEntries.count("TextQuadVS_PTCC") == 1);

	// The viewport covers the whole window
	CHECK(state->viewportCalls > 0);
	CHECK_EQ(state->viewport.x, 0.0f);
	CHECK_EQ(state->viewport.y, 0.0f);
	CHECK_EQ(state->viewport.width, 640.0f);
	CHECK_EQ(state->viewport.height, 480.0f);
	CHECK_EQ(state->viewport.minDepth, 0.0f);
	CHECK_EQ(state->viewport.maxDepth, 1.0f);

	CHECK_EQ(renderer.viewPortSize(TargetChains::Screen).x, 640);
	CHECK_EQ(renderer.viewPortSize(TargetChains::Screen).y, 480);
	CHECK(renderer.needsUpdate());

	CHECK_EQ(state->badHandleUses, 0);
}

TEST_CASE(RendererRhi, DestructionReleasesEveryHandleBeforeTheDevice)
{
	std::shared_ptr<MockState> state;
	{
		RendererFixture fixture;
		state = fixture.state;

		// Something of every kind is alive
		CHECK(state->buffers.size() > 0);
		CHECK(state->textures.size() > 0);
		CHECK(state->samplers.size() > 0);
		CHECK(state->renderTargets.size() > 0);
		CHECK(state->depthTargets.size() > 0);
		CHECK(state->swapChains.size() > 0);
		CHECK(state->vertexShaders.size() > 0);
		CHECK(state->pixelShaders.size() > 0);
		CHECK(!state->deviceDestroyed);
	}

	CHECK(state->resourcesCreated() > 0);
	CHECK(state->flushCalls >= 1);
	checkCleanShutdown(*state);
}

TEST_CASE(RendererRhi, SceneVolumeAndCaptureResourcesAreAllReleased)
{
	std::shared_ptr<MockState> state;
	{
		ViewerFixture fixture;
		state = fixture.state;
		Renderer* renderer = fixture.renderer();

		// Polygons, a two-channel volume, a few frames, a resize and a capture
		addTriangle(renderer, 1, Color(1.0f, 0.0f, 0.0f, 1.0f));
		addTriangle(renderer, 2, Color(0.0f, 1.0f, 0.0f, 1.0f));

		const Vec<size_t> dims(4, 3, 2);
		renderer->initVolumeInfo(1, 2, dims, Vec<float>(1.0f, 1.0f, 1.0f), false);
		const std::vector<unsigned char> image(2 * dims.product(), 0x7F);
		GraphicObjectNode* volumeNode = renderer->getVolumeInfo()->createNode(GraphicObjectTypes::OriginalVolume, 0, image.data());
		renderer->attachToRootScene(volumeNode, Renderer::Section::Main, 0);

		renderer->renderAll(TargetChains::Screen);
		renderer->resizeViewPort(Vec<int>(96, 72, 1), TargetChains::Screen);
		renderer->renderAll(TargetChains::Screen);

		Vec<size_t> captureDims;
		unsigned char* pixels = renderer->captureWindow(captureDims);
		CHECK(pixels != nullptr);
		delete[] pixels;

		CHECK_EQ(state->textures.size(), size_t(3));		// font atlas + two channels
		CHECK(state->draws.size() > 0);
		CHECK_EQ(state->badHandleUses, 0);
	}

	checkCleanShutdown(*state);
}

TEST_CASE(RendererRhi, InitReportsDeviceFailureAndLeaksNothing)
{
	ShaderDir shaders;
	std::shared_ptr<MockState> state = std::make_shared<MockState>();
	state->failInitialize = true;

	{
		ViewerContext ctx;
		const long result = ctx.initRenderResources(shaders.path(), testViewport, nullptr, std::make_unique<MockGpuDevice>(state));
		CHECK(result < 0);

		CHECK_EQ(state->initializeCalls, 1);
		CHECK_EQ(state->resourcesCreated(), 0);

		// The reason reaches the client
		REQUIRE(ctx.msgQueueToMex.hasError());
		const RtnMessage err = ctx.msgQueueToMex.getNextMessage();
		CHECK(err.message.find("mock device refused to start") != std::string::npos);

		// The cameras are only created once the renderer is up
		CHECK(ctx.cameraDefaultMesh == nullptr);
	}

	checkCleanShutdown(*state);
}

TEST_CASE(RendererRhi, InitThrowsWithoutFallbackShadersAndLeaksNothing)
{
	// The fallback shaders are the last line of defence; failing to build one is fatal
	for ( const std::string failing : {"FallbackVS_PTC", "FallbackPS"} )
	{
		ShaderDir shaders;
		std::shared_ptr<MockState> state = std::make_shared<MockState>();
		if ( failing == "FallbackPS" )
			state->failPixelEntries.insert(failing);
		else
			state->failVertexEntries.insert(failing);

		bool threw = false;
		{
			Renderer renderer(nullptr, std::make_unique<MockGpuDevice>(state));
			try
			{
				renderer.init(shaders.path(), testViewport);
			}
			catch ( const std::runtime_error& )
			{
				threw = true;
			}

			// Whatever was created before the failure is still owned by the renderer
			CHECK(state->resourcesCreated() > 0);
		}

		CHECK(threw);
		checkCleanShutdown(*state);
	}
}

//////////////////////////////////////////////////////////////////////////
// Viewport, clear, present, readback
//////////////////////////////////////////////////////////////////////////

TEST_CASE(RendererRhi, DpiScaleAndResizeRebuildTheScreenTargets)
{
	RendererFixture fixture;
	MockState& state = *fixture.state;
	Renderer& renderer = *fixture.renderer;

	REQUIRE(state.swapChains.size() == 1);
	const uint32_t swapChainId = state.swapChains.begin()->first;
	const GpuRenderTargetHandle backBuffer = state.swapChains[swapChainId].renderTarget;
	const int depthTargetsBefore = state.depthTargetsCreated;

	// 200% scale renders at half the window resolution
	renderer.setDpiScale(200, TargetChains::Screen);

	CHECK_EQ(renderer.viewPortSize(TargetChains::Screen).x, 32);
	CHECK_EQ(renderer.viewPortSize(TargetChains::Screen).y, 24);
	CHECK_EQ(state.resizeSwapChainCalls, 1);
	CHECK_EQ(state.swapChains[swapChainId].width, uint32_t(32));
	CHECK_EQ(state.swapChains[swapChainId].height, uint32_t(24));
	CHECK_EQ(state.viewport.width, 32.0f);
	CHECK_EQ(state.viewport.height, 24.0f);

	// The swap chain and its back-buffer handle survive; the depth target is rebuilt
	CHECK_EQ(state.swapChains.size(), size_t(1));
	CHECK(state.swapChains[swapChainId].renderTarget == backBuffer);
	CHECK_EQ(state.depthTargetsCreated, depthTargetsBefore + 1);
	CHECK_EQ(state.depthTargets.size(), size_t(2));

	int numScreenSized = 0;
	for ( const auto& it : state.depthTargets )
		numScreenSized += (it.second.width == 32 && it.second.height == 24) ? 1 : 0;
	CHECK_EQ(numScreenSized, 1);

	// The capture chain was not touched
	CHECK_EQ(renderer.viewPortSize(TargetChains::Capture).x, 64);
	CHECK_EQ(renderer.viewPortSize(TargetChains::Capture).y, 48);

	// A window resize is scaled the same way
	renderer.resizeViewPort(Vec<int>(800, 600, 1), TargetChains::Screen);
	CHECK_EQ(renderer.viewPortSize(TargetChains::Screen).x, 400);
	CHECK_EQ(renderer.viewPortSize(TargetChains::Screen).y, 300);
	CHECK_EQ(state.resizeSwapChainCalls, 2);
	CHECK_EQ(state.swapChains[swapChainId].width, uint32_t(400));
	CHECK_EQ(state.swapChains[swapChainId].height, uint32_t(300));
	CHECK_EQ(state.viewport.width, 400.0f);
	CHECK_EQ(state.viewport.height, 300.0f);

	// Resizing to the same size leaves the swap chain and depth target alone
	const int depthTargetsAfter = state.depthTargetsCreated;
	renderer.resizeViewPort(Vec<int>(800, 600, 1), TargetChains::Screen);
	CHECK_EQ(state.resizeSwapChainCalls, 2);
	CHECK_EQ(state.depthTargetsCreated, depthTargetsAfter);

	// Back to 100%
	renderer.setDpiScale(100, TargetChains::Screen);
	CHECK_EQ(renderer.viewPortSize(TargetChains::Screen).x, 800);
	CHECK_EQ(renderer.viewPortSize(TargetChains::Screen).y, 600);
	CHECK_EQ(state.swapChains[swapChainId].width, uint32_t(800));

	CHECK_EQ(state.renderTargets.size(), size_t(2));
	CHECK_EQ(state.depthTargets.size(), size_t(2));
	CHECK_EQ(state.badDestroys, 0);
	CHECK_EQ(state.badHandleUses, 0);
}

TEST_CASE(RendererRhi, ResizingTheCaptureChainReplacesTheReadbackTarget)
{
	RendererFixture fixture;
	MockState& state = *fixture.state;
	Renderer& renderer = *fixture.renderer;

	const int renderTargetsBefore = state.renderTargetsCreated;

	renderer.resizeViewPort(Vec<int>(20, 10, 1), TargetChains::Capture);

	CHECK_EQ(renderer.viewPortSize(TargetChains::Capture).x, 20);
	CHECK_EQ(renderer.viewPortSize(TargetChains::Capture).y, 10);
	CHECK_EQ(state.renderTargetsCreated, renderTargetsBefore + 1);
	CHECK_EQ(state.renderTargets.size(), size_t(2));
	CHECK_EQ(state.resizeSwapChainCalls, 0);

	int numReadback = 0;
	for ( const auto& it : state.renderTargets )
	{
		if ( !it.second.readback )
			continue;

		++numReadback;
		CHECK_EQ(it.second.width, uint32_t(20));
		CHECK_EQ(it.second.height, uint32_t(10));
	}
	CHECK_EQ(numReadback, 1);

	// The screen chain keeps its size
	CHECK_EQ(renderer.viewPortSize(TargetChains::Screen).x, 64);
	CHECK_EQ(state.badDestroys, 0);
}

TEST_CASE(RendererRhi, ScreenFrameClearsDrawsTextAndPresents)
{
	ViewerFixture fixture;
	MockState& state = *fixture.state;
	Renderer* renderer = fixture.renderer();

	REQUIRE(state.swapChains.size() == 1);
	const GpuRenderTargetHandle backBuffer = state.swapChains.begin()->second.renderTarget;

	renderer->setBackgroundColor(Vec<float>(0.1f, 0.2f, 0.3f));
	renderer->renderAll(TargetChains::Screen);

	// The back buffer is cleared once, to the opaque background color
	REQUIRE(state.colorClears.size() == 1);
	CHECK(state.colorClears[0].target == backBuffer);
	CHECK_EQ(state.colorClears[0].color[0], 0.1f);
	CHECK_EQ(state.colorClears[0].color[1], 0.2f);
	CHECK_EQ(state.colorClears[0].color[2], 0.3f);
	CHECK_EQ(state.colorClears[0].color[3], 1.0f);

	// Depth is cleared at the start, before the scene, and before the widget
	REQUIRE(state.depthClears.size() == 3);
	for ( const MockState::DepthClear& clear : state.depthClears )
	{
		CHECK(bool(clear.target));
		CHECK(clear.target == state.depthClears[0].target);
		CHECK_EQ(clear.depth, 1.0f);
	}

	// The only thing in an empty scene is the "Frame:1" overlay: 7 glyph quads
	REQUIRE(state.draws.size() == 1);
	const DrawRecord& textDraw = state.draws[0];
	CHECK_EQ(textDraw.indexCount, uint32_t(7 * 2 * 3));
	CHECK_EQ(textDraw.vertexEntry, std::string("TextQuadVS_PTCC"));
	CHECK_EQ(textDraw.pixelEntry, std::string("TextQuadPS"));
	CHECK_EQ(textDraw.stride, uint32_t(ptccVertSize));
	CHECK(textDraw.renderTarget == backBuffer);
	CHECK(textDraw.depthTarget == state.depthClears[0].target);
	CHECK_EQ(textDraw.vertexConsts.size(), sizeof(Renderer::VertexShaderConstBuffer));

	// Its vertices were streamed into the dynamic buffer just before the draw
	REQUIRE(state.buffers.count(textDraw.vertexBuffer.id) == 1);
	const MockBuffer& textVerts = state.buffers[textDraw.vertexBuffer.id];
	CHECK(textVerts.access == GpuBufferAccess::DynamicWrite);
	CHECK_EQ(textVerts.dynamicUpdates, 1);
	CHECK_EQ(textVerts.lastDynamicSize, size_t(7 * 4) * ptccVertSize);

	// The font atlas is bound with its point sampler
	REQUIRE(textDraw.textures.size() == 1);
	REQUIRE(textDraw.samplers.size() == 1);
	REQUIRE(state.textures.count(textDraw.textures[0].id) == 1);
	CHECK_EQ(state.textures[textDraw.textures[0].id].depth, uint32_t(0));
	REQUIRE(state.samplers.count(textDraw.samplers[0].id) == 1);
	CHECK(state.samplers[textDraw.samplers[0].id] == GpuFilterMode::Nearest);

	// Presented once without vsync, then the targets are released
	CHECK_EQ(state.presentCalls, 1);
	CHECK_EQ(state.lastSyncInterval, uint32_t(0));
	CHECK(!state.boundRenderTarget);
	CHECK(!state.boundDepthTarget);

	// renderUpdate() only draws when something changed
	renderer->renderUpdate();
	CHECK_EQ(state.presentCalls, 2);
	renderer->renderUpdate();
	CHECK_EQ(state.presentCalls, 2);
	renderer->forceUpdate();
	renderer->renderUpdate();
	CHECK_EQ(state.presentCalls, 3);

	CHECK_EQ(state.badHandleUses, 0);
}

TEST_CASE(RendererRhi, CaptureRendersOffscreenAndReadsBack)
{
	ViewerFixture fixture;
	MockState& state = *fixture.state;
	Renderer* renderer = fixture.renderer();

	GpuRenderTargetHandle readbackTarget;
	for ( const auto& it : state.renderTargets )
	{
		if ( it.second.readback )
			readbackTarget.id = it.first;
	}
	REQUIRE(bool(readbackTarget));

	Vec<size_t> dims(0, 0, 0);
	std::unique_ptr<unsigned char[]> pixels(renderer->captureWindow(dims));
	REQUIRE(pixels != nullptr);

	CHECK_EQ(dims.x, size_t(64));
	CHECK_EQ(dims.y, size_t(48));
	CHECK_EQ(state.readbackCalls, 1);

	// The frame went to the offscreen target and was never presented
	REQUIRE(state.colorClears.size() == 1);
	CHECK(state.colorClears[0].target == readbackTarget);
	REQUIRE(state.draws.size() == 1);
	CHECK(state.draws[0].renderTarget == readbackTarget);
	CHECK_EQ(state.presentCalls, 0);

	// Rows come back tightly packed, top row first
	const size_t x = 5;
	const size_t y = 3;
	const unsigned char* pixel = pixels.get() + 4 * (y * dims.x + x);
	CHECK_EQ(int(pixel[0]), int(x));
	CHECK_EQ(int(pixel[1]), int(y));
	CHECK_EQ(int(pixel[2]), 0x40);
	CHECK_EQ(int(pixel[3]), 0x00);

	const unsigned char* lastPixel = pixels.get() + 4 * (dims.x * dims.y - 1);
	CHECK_EQ(int(lastPixel[0]), 63);
	CHECK_EQ(int(lastPixel[1]), 47);

	// A failed readback is reported, not returned as garbage
	state.failReadback = true;
	Vec<size_t> failedDims;
	CHECK(renderer->captureWindow(failedDims) == nullptr);
	CHECK_EQ(state.readbackCalls, 2);

	CHECK_EQ(state.badHandleUses, 0);
}

TEST_CASE(RendererRhi, CaptureToFileWritesNumberedPngs)
{
	ViewerFixture fixture;
	MockState& state = *fixture.state;
	Renderer* renderer = fixture.renderer();

	renderer->resizeViewPort(Vec<int>(16, 8, 1), TargetChains::Capture);
	renderer->setCaptureFilePath(fixture.shaders.path());
	renderer->setCaptureFileName("shot");

	std::string firstFile;
	CHECK_EQ(renderer->captureWindow(&firstFile), 0L);
	CHECK(firstFile.find("shot_00001.png") != std::string::npos);

	std::string secondFile;
	CHECK_EQ(renderer->captureWindow(&secondFile), 0L);
	CHECK(secondFile.find("shot_00002.png") != std::string::npos);
	CHECK_EQ(state.readbackCalls, 2);

	for ( const std::string& fileName : {firstFile, secondFile} )
	{
		std::ifstream file(fileName, std::ios::binary);
		REQUIRE(file.good());

		unsigned char signature[8] = {};
		file.read(reinterpret_cast<char*>(signature), sizeof(signature));
		const unsigned char pngSignature[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
		CHECK(std::memcmp(signature, pngSignature, sizeof(pngSignature)) == 0);
	}

	// A failed readback writes nothing and reports failure
	state.failReadback = true;
	std::string failedFile;
	CHECK_EQ(renderer->captureWindow(&failedFile), -1L);
	CHECK(failedFile.find("shot_00003.png") != std::string::npos);
	CHECK(!std::filesystem::exists(failedFile));

	// The filename is optional
	state.failReadback = false;
	CHECK_EQ(renderer->captureWindow(nullptr), 0L);
}

//////////////////////////////////////////////////////////////////////////
// Shader registry
//////////////////////////////////////////////////////////////////////////

TEST_CASE(ShaderRegistry, RegistrationIsCachedPerShaderLayoutAndVariables)
{
	RendererFixture fixture;
	MockState& state = *fixture.state;
	Renderer& renderer = *fixture.renderer;

	const int vsCompiles = state.vertexCompileAttempts;
	const int psCompiles = state.pixelCompileAttempts;

	// The text overlay already registered its shaders: asking again compiles nothing
	const int textVs = renderer.registerVertexShader("TextShader", "TextQuadVS_PTCC", VertexLayout(VertexLayout::Types::PTCC));
	const int textPs = renderer.registerPixelShader("TextShader", "TextQuadPS");
	CHECK_EQ(textVs, 0);
	CHECK_EQ(textPs, 0);
	CHECK_EQ(state.vertexCompileAttempts, vsCompiles);
	CHECK_EQ(state.pixelCompileAttempts, psCompiles);

	// A new shader compiles once, with the layout it was registered for
	const int colorVs = renderer.registerVertexShader("StaticColorShader", "StaticColorVS_PNC", VertexLayout(VertexLayout::Types::PNC));
	CHECK_EQ(colorVs, 1);
	CHECK_EQ(state.vertexCompileAttempts, vsCompiles + 1);
	CHECK_EQ(renderer.registerVertexShader("StaticColorShader", "StaticColorVS_PNC", VertexLayout(VertexLayout::Types::PNC)), colorVs);
	CHECK_EQ(state.vertexCompileAttempts, vsCompiles + 1);

	bool foundColorVs = false;
	for ( const auto& it : state.vertexShaders )
	{
		if ( it.second.entryPoint != "StaticColorVS_PNC" )
			continue;

		foundColorVs = true;
		CHECK_EQ(it.second.source, std::string("// static color shaders\n"));

		REQUIRE(it.second.layout.size() == 3);
		CHECK_EQ(std::string(it.second.layout[0].semantic), std::string("POSITION"));
		CHECK_EQ(std::string(it.second.layout[1].semantic), std::string("NORMAL"));
		CHECK_EQ(std::string(it.second.layout[2].semantic), std::string("COLOR"));
		CHECK_EQ(it.second.layout[2].floatCount, uint32_t(4));
		CHECK_EQ(it.second.layout[2].byteOffset, uint32_t(24));
	}
	CHECK(foundColorVs);

	// The same function with another layout is a different shader
	const int otherLayoutVs = renderer.registerVertexShader("StaticColorShader", "StaticColorVS_PNC", VertexLayout(VertexLayout::Types::PN));
	CHECK(otherLayoutVs != colorVs);
	CHECK_EQ(state.vertexCompileAttempts, vsCompiles + 2);

	// Pixel shaders are keyed on their $variables, which are substituted into the source
	std::map<std::string, std::string> oneChannel;
	oneChannel["NUM_CHAN"] = "1";
	std::map<std::string, std::string> threeChannels;
	threeChannels["NUM_CHAN"] = "3";

	const int volumePs1 = renderer.registerPixelShader("ViewAlignedVolumePS", "ViewAlignedVolumePS", oneChannel);
	const int volumePs3 = renderer.registerPixelShader("ViewAlignedVolumePS", "ViewAlignedVolumePS", threeChannels);
	CHECK(volumePs1 != volumePs3);
	CHECK_EQ(renderer.registerPixelShader("ViewAlignedVolumePS", "ViewAlignedVolumePS", oneChannel), volumePs1);
	CHECK_EQ(state.pixelCompileAttempts, psCompiles + 2);

	std::set<std::string> volumeSources;
	for ( const auto& it : state.pixelShaders )
	{
		if ( it.second.entryPoint == "ViewAlignedVolumePS" )
			volumeSources.insert(it.second.source);
	}
	CHECK_EQ(volumeSources.size(), size_t(2));
	CHECK(volumeSources.count("Texture3D g_txDiffuse[1] : register( t0 );\n") == 1);
	CHECK(volumeSources.count("Texture3D g_txDiffuse[3] : register( t0 );\n") == 1);

	CHECK_EQ(state.badHandleUses, 0);
}

TEST_CASE(ShaderRegistry, FailedVertexShaderDrawsWithTheFallbackPair)
{
	ViewerFixture fixture;
	MockState& state = *fixture.state;
	Renderer* renderer = fixture.renderer();

	state.failVertexEntries.insert("StaticColorVS_PNC");

	const size_t vertexShadersBefore = state.vertexShaders.size();
	addTriangle(renderer, 1, Color(1.0f, 0.0f, 0.0f, 1.0f));

	// Nothing new was compiled for the mesh, and the client was told why
	CHECK_EQ(state.vertexShaders.size(), vertexShadersBefore);
	REQUIRE(fixture.ctx.msgQueueToMex.hasError());
	const RtnMessage err = fixture.ctx.msgQueueToMex.getNextMessage();
	CHECK(err.message.find("Shader Compile Error") != std::string::npos);
	CHECK(err.message.find("StaticColorShader.hlsl") != std::string::npos);
	CHECK(err.message.find("mock error: cannot compile StaticColorVS_PNC") != std::string::npos);

	renderer->renderAll(TargetChains::Screen);

	// The triangle still draws: with the fallback for its layout, and (because a
	// good pixel shader cannot be trusted with it) the fallback pixel shader
	const DrawRecord* draw = state.findDraw("FallbackVS_PNC");
	REQUIRE(draw != nullptr);
	CHECK_EQ(draw->pixelEntry, std::string("FallbackPS"));
	CHECK_EQ(draw->indexCount, uint32_t(3));
	CHECK_EQ(draw->stride, uint32_t(pncVertSize));
	CHECK(state.findDraw("StaticColorVS_PNC") == nullptr);

	// Once the shader file is fixed and saved, the real shaders take over
	state.failVertexEntries.clear();
	CHECK_EQ(renderer->updateRegisteredShaders(), 0);		// nothing changed on disk yet
	fixture.shaders.touchShader("StaticColorShader");
	CHECK(renderer->updateRegisteredShaders() != 0);
	CHECK_EQ(state.vertexShaders.size(), vertexShadersBefore + 1);

	state.draws.clear();
	renderer->renderAll(TargetChains::Screen);

	draw = state.findDraw("StaticColorVS_PNC");
	REQUIRE(draw != nullptr);
	CHECK_EQ(draw->pixelEntry, std::string("StaticColorPS"));
	CHECK(state.findDraw("FallbackVS_PNC") == nullptr);

	// The fallbacks themselves are untouched by all of this
	int numFallbacks = 0;
	for ( const auto& it : state.vertexShaders )
		numFallbacks += (it.second.entryPoint.rfind("FallbackVS_", 0) == 0) ? 1 : 0;
	CHECK_EQ(numFallbacks, numVertexLayouts);

	CHECK_EQ(state.badDestroys, 0);
	CHECK_EQ(state.badHandleUses, 0);
}

TEST_CASE(ShaderRegistry, FailedPixelShaderDrawsWithTheFallbackPixelShader)
{
	ViewerFixture fixture;
	MockState& state = *fixture.state;
	Renderer* renderer = fixture.renderer();

	state.failPixelEntries.insert("StaticColorPS");

	const size_t pixelShadersBefore = state.pixelShaders.size();
	addTriangle(renderer, 1, Color(1.0f, 0.0f, 0.0f, 1.0f));
	CHECK_EQ(state.pixelShaders.size(), pixelShadersBefore);
	CHECK(fixture.ctx.msgQueueToMex.hasError());

	renderer->renderAll(TargetChains::Screen);

	// The vertex shader is fine, so only the pixel shader is substituted
	const DrawRecord* draw = state.findDraw("StaticColorVS_PNC");
	REQUIRE(draw != nullptr);
	CHECK_EQ(draw->pixelEntry, std::string("FallbackPS"));

	// A shader that is still broken after an edit stays on the fallback...
	fixture.shaders.touchShader("StaticColorShader");
	CHECK(renderer->updateRegisteredShaders() != 0);
	CHECK_EQ(state.pixelShaders.size(), pixelShadersBefore);

	state.draws.clear();
	renderer->renderAll(TargetChains::Screen);
	draw = state.findDraw("StaticColorVS_PNC");
	REQUIRE(draw != nullptr);
	CHECK_EQ(draw->pixelEntry, std::string("FallbackPS"));

	// ...and recovers on the edit that fixes it
	state.failPixelEntries.clear();
	fixture.shaders.touchShader("StaticColorShader");
	CHECK(renderer->updateRegisteredShaders() != 0);
	CHECK_EQ(state.pixelShaders.size(), pixelShadersBefore + 1);

	state.draws.clear();
	renderer->renderAll(TargetChains::Screen);
	draw = state.findDraw("StaticColorVS_PNC");
	REQUIRE(draw != nullptr);
	CHECK_EQ(draw->pixelEntry, std::string("StaticColorPS"));

	CHECK_EQ(state.badDestroys, 0);
	CHECK_EQ(state.badHandleUses, 0);
}

TEST_CASE(ShaderRegistry, UpdateRecompilesOnlyEditedShadersAndReleasesTheOldOnes)
{
	ViewerFixture fixture;
	MockState& state = *fixture.state;
	Renderer* renderer = fixture.renderer();

	addTriangle(renderer, 1, Color(1.0f, 0.0f, 0.0f, 1.0f));
	renderer->renderAll(TargetChains::Screen);

	const DrawRecord* draw = state.findDraw("StaticColorVS_PNC");
	REQUIRE(draw != nullptr);
	const GpuVertexShaderHandle oldVs = draw->vertexShader;
	const GpuPixelShaderHandle oldPs = draw->pixelShader;
	const GpuVertexShaderHandle textVs = state.findDraw("TextQuadVS_PTCC")->vertexShader;

	const size_t liveVs = state.vertexShaders.size();
	const size_t livePs = state.pixelShaders.size();
	const int vsCompiles = state.vertexCompileAttempts;
	const int psCompiles = state.pixelCompileAttempts;

	// Nothing was edited: nothing is recompiled
	CHECK_EQ(renderer->updateRegisteredShaders(), 0);
	CHECK_EQ(state.vertexCompileAttempts, vsCompiles);
	CHECK_EQ(state.pixelCompileAttempts, psCompiles);

	// Editing one file rebuilds the vertex and pixel shader that came from it
	fixture.shaders.touchShader("StaticColorShader");
	CHECK(renderer->updateRegisteredShaders() != 0);
	CHECK_EQ(state.vertexCompileAttempts, vsCompiles + 1);
	CHECK_EQ(state.pixelCompileAttempts, psCompiles + 1);

	// The replaced shaders were destroyed, not leaked
	CHECK_EQ(state.vertexShaders.size(), liveVs);
	CHECK_EQ(state.pixelShaders.size(), livePs);
	CHECK(state.vertexShaders.count(oldVs.id) == 0);
	CHECK(state.pixelShaders.count(oldPs.id) == 0);
	CHECK(state.vertexShaders.count(textVs.id) == 1);

	// The update is remembered: a second pass has nothing to do
	CHECK_EQ(renderer->updateRegisteredShaders(), 0);
	CHECK_EQ(state.vertexCompileAttempts, vsCompiles + 1);

	// The next frame binds the new shaders, never the destroyed ones
	state.draws.clear();
	renderer->renderAll(TargetChains::Screen);

	draw = state.findDraw("StaticColorVS_PNC");
	REQUIRE(draw != nullptr);
	CHECK(draw->vertexShader != oldVs);
	CHECK(draw->pixelShader != oldPs);
	CHECK(state.vertexShaders.count(draw->vertexShader.id) == 1);
	CHECK(state.pixelShaders.count(draw->pixelShader.id) == 1);

	CHECK_EQ(state.badDestroys, 0);
	CHECK_EQ(state.badHandleUses, 0);
}

TEST_CASE(ShaderRegistry, ClearingTheListsReleasesShadersAndInvalidatesTheCache)
{
	RendererFixture fixture;
	MockState& state = *fixture.state;
	Renderer& renderer = *fixture.renderer;

	renderer.registerVertexShader("StaticColorShader", "StaticColorVS_PNC", VertexLayout(VertexLayout::Types::PNC));
	renderer.registerPixelShader("StaticColorShader", "StaticColorPS");

	// A shader that failed to compile holds a fallback, which a clear must not release
	state.failVertexEntries.insert("ViewAlignedVS_PT");
	const int brokenVs = renderer.registerVertexShader("ViewAlignedVS", "ViewAlignedVS_PT", VertexLayout(VertexLayout::Types::PT));
	CHECK_EQ(brokenVs, 2);
	state.failVertexEntries.clear();

	CHECK_EQ(state.vertexShaders.size(), size_t(numVertexLayouts + 2));
	CHECK_EQ(state.pixelShaders.size(), size_t(3));

	renderer.clearVertexShaderList();

	// Only the fallbacks are left
	CHECK_EQ(state.vertexShaders.size(), size_t(numVertexLayouts));
	for ( const auto& it : state.vertexShaders )
		CHECK(it.second.entryPoint.rfind("FallbackVS_", 0) == 0);
	CHECK_EQ(state.pixelShaders.size(), size_t(3));

	renderer.clearPixelShaderList();

	REQUIRE(state.pixelShaders.size() == 1);
	CHECK_EQ(state.pixelShaders.begin()->second.entryPoint, std::string("FallbackPS"));

	// The lookup cache went with them: registering again recompiles from index 0
	const int vsCompiles = state.vertexCompileAttempts;
	const int psCompiles = state.pixelCompileAttempts;

	CHECK_EQ(renderer.registerVertexShader("StaticColorShader", "StaticColorVS_PNC", VertexLayout(VertexLayout::Types::PNC)), 0);
	CHECK_EQ(renderer.registerPixelShader("StaticColorShader", "StaticColorPS"), 0);
	CHECK_EQ(state.vertexCompileAttempts, vsCompiles + 1);
	CHECK_EQ(state.pixelCompileAttempts, psCompiles + 1);
	CHECK_EQ(state.vertexShaders.size(), size_t(numVertexLayouts + 1));
	CHECK_EQ(state.pixelShaders.size(), size_t(2));

	// Clearing an already empty list is harmless
	renderer.clearVertexShaderList();
	renderer.clearVertexShaderList();
	renderer.clearPixelShaderList();
	renderer.clearPixelShaderList();
	CHECK_EQ(state.vertexShaders.size(), size_t(numVertexLayouts));
	CHECK_EQ(state.pixelShaders.size(), size_t(1));

	// So is dropping the fallbacks before the renderer goes away
	renderer.clearFallbackShaders();
	renderer.clearFallbackShaders();
	CHECK_EQ(state.vertexShaders.size(), size_t(0));
	CHECK_EQ(state.pixelShaders.size(), size_t(0));

	CHECK_EQ(state.badDestroys, 0);
}

//////////////////////////////////////////////////////////////////////////
// Meshes
//////////////////////////////////////////////////////////////////////////

TEST_CASE(MeshRhi, StaticColorMeshUploadsInterleavedVerticesAndIndices)
{
	RendererFixture fixture;
	MockState& state = *fixture.state;

	const size_t buffersBefore = state.buffers.size();
	const int destroysBefore = state.destroyCalls;
	std::set<uint32_t> existing;
	for ( const auto& it : state.buffers )
		existing.insert(it.first);

	{
		const Color color(0.25f, 0.5f, 0.75f, 1.0f);
		StaticColorMesh mesh(fixture.renderer.get(), triFaces, triVerts, triNorms, color);

		REQUIRE(state.buffers.size() == buffersBefore + 2);

		const MockBuffer* vertexBuffer = nullptr;
		const MockBuffer* indexBuffer = nullptr;
		for ( const auto& it : state.buffers )
		{
			if ( existing.count(it.first) > 0 )
				continue;

			if ( it.second.usage == GpuBufferUsage::Vertex )
				vertexBuffer = &it.second;
			else if ( it.second.usage == GpuBufferUsage::Index )
				indexBuffer = &it.second;
		}

		REQUIRE(vertexBuffer != nullptr);
		REQUIRE(indexBuffer != nullptr);

		// Static geometry never changes after upload
		CHECK(vertexBuffer->access == GpuBufferAccess::Immutable);
		CHECK(indexBuffer->access == GpuBufferAccess::Immutable);

		// Position, normal and the per-vertex copy of the color, interleaved
		REQUIRE(vertexBuffer->data.size() == triVerts.size() * pncVertSize);
		for ( size_t v = 0; v < triVerts.size(); ++v )
		{
			const size_t base = v * pncVertSize;
			for ( size_t i = 0; i < 3; ++i )
			{
				CHECK_EQ(floatAt(vertexBuffer->data, base + 0 + 4 * i), triVerts[v].e[i]);
				CHECK_EQ(floatAt(vertexBuffer->data, base + 12 + 4 * i), triNorms[v].e[i]);
			}

			checkFloat4(vertexBuffer->data, base + 24, 0.25f, 0.5f, 0.75f, 1.0f);
		}

		// Three 32-bit indices per face
		REQUIRE(indexBuffer->data.size() == triFaces.size() * 3 * sizeof(uint32_t));
		uint32_t indices[3];
		std::memcpy(indices, indexBuffer->data.data(), sizeof(indices));
		CHECK_EQ(indices[0], uint32_t(0));
		CHECK_EQ(indices[1], uint32_t(1));
		CHECK_EQ(indices[2], uint32_t(2));

		// The mesh asked for the shader that matches its layout
		bool foundShader = false;
		for ( const auto& it : state.vertexShaders )
			foundShader = foundShader || (it.second.entryPoint == "StaticColorVS_PNC");
		CHECK(foundShader);
	}

	// Both buffers went back to the device with the mesh
	CHECK_EQ(state.buffers.size(), buffersBefore);
	CHECK_EQ(state.destroyCalls, destroysBefore + 2);
	CHECK_EQ(state.badDestroys, 0);
}

TEST_CASE(MeshRhi, StaticColorMeshKeepsPerVertexColors)
{
	RendererFixture fixture;
	MockState& state = *fixture.state;

	std::set<uint32_t> existing;
	for ( const auto& it : state.buffers )
		existing.insert(it.first);

	const std::vector<Color> colors = {
		Color(1.0f, 0.0f, 0.0f, 1.0f), Color(0.0f, 1.0f, 0.0f, 0.5f), Color(0.0f, 0.0f, 1.0f, 0.25f)};
	StaticColorMesh mesh(fixture.renderer.get(), triFaces, triVerts, triNorms, colors);

	const MockBuffer* vertexBuffer = nullptr;
	for ( const auto& it : state.buffers )
	{
		if ( existing.count(it.first) == 0 && it.second.usage == GpuBufferUsage::Vertex )
			vertexBuffer = &it.second;
	}
	REQUIRE(vertexBuffer != nullptr);

	for ( size_t v = 0; v < colors.size(); ++v )
		checkFloat4(vertexBuffer->data, v * pncVertSize + 24, colors[v].e[0], colors[v].e[1], colors[v].e[2], colors[v].e[3]);
}

TEST_CASE(MeshRhi, EmptyMeshCreatesNoBuffersAndDestroysNothing)
{
	RendererFixture fixture;
	MockState& state = *fixture.state;

	const int buffersCreated = state.buffersCreated;
	const int destroysBefore = state.destroyCalls;
	{
		const std::vector<Vec<uint32_t>> noFaces;
		const std::vector<Vec<float>> noVerts;
		StaticColorMesh mesh(fixture.renderer.get(), noFaces, noVerts, noVerts, Color(1.0f, 1.0f, 1.0f, 1.0f));
		CHECK_EQ(state.buffersCreated, buffersCreated);
	}

	CHECK_EQ(state.destroyCalls, destroysBefore);
	CHECK_EQ(state.badDestroys, 0);
}

TEST_CASE(MeshRhi, TextQuadsStreamVerticesThroughADynamicBuffer)
{
	RendererFixture fixture;
	MockState& state = *fixture.state;

	const size_t buffersBefore = state.buffers.size();
	std::set<uint32_t> existing;
	for ( const auto& it : state.buffers )
		existing.insert(it.first);

	{
		const size_t maxQuads = 3;
		TextQuads quads(fixture.renderer.get(), maxQuads);

		REQUIRE(state.buffers.size() == buffersBefore + 2);

		MockBuffer* vertexBuffer = nullptr;
		const MockBuffer* indexBuffer = nullptr;
		for ( auto& it : state.buffers )
		{
			if ( existing.count(it.first) > 0 )
				continue;

			if ( it.second.usage == GpuBufferUsage::Vertex )
				vertexBuffer = &it.second;
			else if ( it.second.usage == GpuBufferUsage::Index )
				indexBuffer = &it.second;
		}

		REQUIRE(vertexBuffer != nullptr);
		REQUIRE(indexBuffer != nullptr);

		// Room for every quad up front; the vertices are rewritten each frame
		CHECK(vertexBuffer->access == GpuBufferAccess::DynamicWrite);
		CHECK_EQ(vertexBuffer->data.size(), maxQuads * 4 * ptccVertSize);

		// The indices never change: two triangles per quad
		CHECK(indexBuffer->access == GpuBufferAccess::Immutable);
		REQUIRE(indexBuffer->data.size() == maxQuads * 2 * 3 * sizeof(uint32_t));
		std::vector<uint32_t> indices(maxQuads * 6);
		std::memcpy(indices.data(), indexBuffer->data.data(), indexBuffer->data.size());
		const uint32_t expectedSecondQuad[6] = {4, 5, 7, 5, 6, 7};
		for ( size_t i = 0; i < 6; ++i )
			CHECK_EQ(indices[6 + i], expectedSecondQuad[i]);

		// Nothing to upload yet
		quads.updateResources();
		CHECK_EQ(vertexBuffer->dynamicUpdates, 0);

		const Vec<float> pos[4] = {
			Vec<float>(1.0f, 2.0f, 0.0f), Vec<float>(1.0f, 4.0f, 0.0f), Vec<float>(3.0f, 4.0f, 0.0f), Vec<float>(3.0f, 2.0f, 0.0f)};
		const Vec<float> uv[4] = {
			Vec<float>(0.1f, 0.2f, 0.0f), Vec<float>(0.1f, 0.4f, 0.0f), Vec<float>(0.3f, 0.4f, 0.0f), Vec<float>(0.3f, 0.2f, 0.0f)};
		const Color fg(1.0f, 0.5f, 0.25f, 1.0f);
		const Color bg(0.0f, 0.125f, 0.0f, 0.5f);

		CHECK(quads.addQuad(pos, uv, fg, bg));
		quads.updateResources();

		// Only the quads in use are sent
		CHECK_EQ(vertexBuffer->dynamicUpdates, 1);
		CHECK_EQ(vertexBuffer->lastDynamicSize, size_t(4) * ptccVertSize);

		for ( size_t v = 0; v < 4; ++v )
		{
			const size_t base = v * ptccVertSize;
			for ( size_t i = 0; i < 3; ++i )
			{
				CHECK_EQ(floatAt(vertexBuffer->data, base + 0 + 4 * i), pos[v].e[i]);
				CHECK_EQ(floatAt(vertexBuffer->data, base + 12 + 4 * i), uv[v].e[i]);
			}

			checkFloat4(vertexBuffer->data, base + 24, 1.0f, 0.5f, 0.25f, 1.0f);
			checkFloat4(vertexBuffer->data, base + 40, 0.0f, 0.125f, 0.0f, 0.5f);
		}

		// Filling up: the fourth quad does not fit
		CHECK(quads.addQuad(pos, uv, fg, bg));
		CHECK(quads.addQuad(pos, uv, fg, bg));
		CHECK(!quads.addQuad(pos, uv, fg, bg));

		quads.updateResources();
		CHECK_EQ(vertexBuffer->dynamicUpdates, 2);
		CHECK_EQ(vertexBuffer->lastDynamicSize, maxQuads * 4 * ptccVertSize);

		// After a clear there is nothing to upload, and room again
		quads.clearQuads();
		quads.updateResources();
		CHECK_EQ(vertexBuffer->dynamicUpdates, 2);
		CHECK(quads.addQuad(pos, uv, fg, bg));
	}

	CHECK_EQ(state.buffers.size(), buffersBefore);
	CHECK_EQ(state.badDestroys, 0);
	CHECK_EQ(state.badHandleUses, 0);
}

//////////////////////////////////////////////////////////////////////////
// Materials
//////////////////////////////////////////////////////////////////////////

TEST_CASE(MaterialRhi, PolygonMaterialPacksConstantsAndLooksUpStates)
{
	ViewerFixture fixture;
	MockState& state = *fixture.state;
	Renderer* renderer = fixture.renderer();

	std::shared_ptr<PolygonMaterial> material;
	GraphicObjectNode* node = addTriangle(renderer, 1, Color(1.0f, 0.0f, 0.0f, 1.0f), &material);

	// The constant buffer is created on first use, not with the material
	const size_t constBuffersBefore = state.countBuffers(GpuBufferUsage::Constant);

	material->setColorModifier(Vec<float>(0.5f, 0.25f, 0.125f), 0.75f);
	renderer->renderAll(TargetChains::Screen);

	const DrawRecord* draw = state.findDraw("StaticColorVS_PNC");
	REQUIRE(draw != nullptr);
	CHECK_EQ(draw->pixelEntry, std::string("StaticColorPS"));
	CHECK_EQ(draw->indexCount, uint32_t(3));
	CHECK_EQ(draw->stride, uint32_t(pncVertSize));

	// flags (lighting on, attenuation off), then the color modifier
	REQUIRE(draw->pixelConsts.size() == 32);
	checkFloat4(draw->pixelConsts, 0, 1.0f, 0.0f, 0.0f, 0.0f);
	checkFloat4(draw->pixelConsts, 16, 0.5f, 0.25f, 0.125f, 0.75f);

	REQUIRE(state.buffers.count(draw->pixelConstBuffer.id) == 1);
	CHECK(state.buffers[draw->pixelConstBuffer.id].usage == GpuBufferUsage::Constant);
	CHECK(state.buffers[draw->pixelConstBuffer.id].access == GpuBufferAccess::Default);

	// One for the polygon and one for the text overlay
	CHECK_EQ(state.countBuffers(GpuBufferUsage::Constant), constBuffersBefore + 2);

	// The transforms are in the shared vertex constants; polygons are clipped to the volume
	REQUIRE(draw->vertexConsts.size() == sizeof(Renderer::VertexShaderConstBuffer));
	checkFloat4(draw->vertexConsts, 192, -Renderer::cornerVolumeDist, Renderer::cornerVolumeDist, 0.0f, 0.0f);

	// A polygon binds no textures of its own
	CHECK(draw->textures.empty());

	// Solid, no culling, depth tested
	const GpuRasterStateHandle solidState = draw->rasterState;
	const GpuDepthStateHandle depthState = draw->depthState;
	REQUIRE(state.rasterStates.count(solidState.id) == 1);
	CHECK(!state.rasterStates[solidState.id].wireframe);
	CHECK(state.rasterStates[solidState.id].cullMode == GpuCullMode::None);
	REQUIRE(state.depthStates.count(depthState.id) == 1);
	CHECK(state.depthStates[depthState.id]);

	// Changing the material's properties selects different cached states
	node->setWireframe(true);
	node->setLightOn(false);
	material->setCullMode(Material::CullBack);
	material->setColorModifier(Vec<float>(1.0f, 1.0f, 1.0f), 0.5f);

	state.draws.clear();
	renderer->renderAll(TargetChains::Screen);

	draw = state.findDraw("StaticColorVS_PNC");
	REQUIRE(draw != nullptr);
	CHECK(draw->rasterState != solidState);
	REQUIRE(state.rasterStates.count(draw->rasterState.id) == 1);
	CHECK(state.rasterStates[draw->rasterState.id].wireframe);
	CHECK(state.rasterStates[draw->rasterState.id].cullMode == GpuCullMode::Back);
	CHECK(draw->depthState == depthState);

	checkFloat4(draw->pixelConsts, 0, 0.0f, 0.0f, 0.0f, 0.0f);
	checkFloat4(draw->pixelConsts, 16, 1.0f, 1.0f, 1.0f, 0.5f);

	// The same constant buffer is updated in place, not recreated
	CHECK_EQ(state.countBuffers(GpuBufferUsage::Constant), constBuffersBefore + 2);

	// Going back finds the first state again rather than making a new one
	const size_t numRasterStates = state.rasterStates.size();
	material->setCullMode(Material::CullNone);
	node->setWireframe(false);

	state.draws.clear();
	renderer->renderAll(TargetChains::Screen);

	draw = state.findDraw("StaticColorVS_PNC");
	REQUIRE(draw != nullptr);
	CHECK(draw->rasterState == solidState);
	CHECK_EQ(state.rasterStates.size(), numRasterStates);

	CHECK_EQ(state.badHandleUses, 0);
}

TEST_CASE(MaterialRhi, MaterialsShareCachedPipelineStates)
{
	RendererFixture fixture;
	MockState& state = *fixture.state;
	Renderer* renderer = fixture.renderer.get();

	const GpuRasterStateHandle solid = renderer->getRasterizerState(false, GpuCullMode::None);
	const GpuRasterStateHandle wire = renderer->getRasterizerState(true, GpuCullMode::None);
	const GpuRasterStateHandle cullBack = renderer->getRasterizerState(false, GpuCullMode::Back);
	const GpuRasterStateHandle cullFront = renderer->getRasterizerState(false, GpuCullMode::Front);

	CHECK(bool(solid));
	CHECK(solid != wire);
	CHECK(solid != cullBack);
	CHECK(cullBack != cullFront);
	CHECK(renderer->getRasterizerState(false, GpuCullMode::None) == solid);
	CHECK(renderer->getRasterizerState(true, GpuCullMode::None) == wire);

	const GpuDepthStateHandle depthOn = renderer->getDepthStencilState(true);
	const GpuDepthStateHandle depthOff = renderer->getDepthStencilState(false);
	CHECK(bool(depthOn));
	CHECK(depthOn != depthOff);
	CHECK(renderer->getDepthStencilState(true) == depthOn);

	// Any number of materials reuse the states the device already has
	const size_t numRasterStates = state.rasterStates.size();
	const size_t numDepthStates = state.depthStates.size();
	{
		PolygonMaterial a(renderer);
		PolygonMaterial b(renderer);
		TextMaterial c(renderer);
		b.setWireframe(true);

		CHECK_EQ(state.rasterStates.size(), numRasterStates);
		CHECK_EQ(state.depthStates.size(), numDepthStates);
	}

	// Pipeline states belong to the device: destroying materials frees none of them
	CHECK_EQ(state.rasterStates.size(), numRasterStates);
	CHECK_EQ(state.badDestroys, 0);
}

TEST_CASE(MaterialRhi, StaticVolumeMaterialBindsChannelTexturesAndPacksParams)
{
	ViewerFixture fixture;
	MockState& state = *fixture.state;
	Renderer* renderer = fixture.renderer();

	const int numChannels = 2;
	const Vec<size_t> dims(4, 3, 2);
	const size_t voxels = dims.product();

	renderer->initVolumeInfo(1, numChannels, dims, Vec<float>(1.0f, 1.0f, 1.0f), false);
	VolumeInfo* volInfo = renderer->getVolumeInfo();
	REQUIRE(volInfo != nullptr);

	// Channel 0 counts up, channel 1 counts down
	std::vector<unsigned char> image(numChannels * voxels);
	for ( size_t i = 0; i < voxels; ++i )
	{
		image[i] = static_cast<unsigned char>(i);
		image[voxels + i] = static_cast<unsigned char>(255 - i);
	}

	const size_t texturesBefore = state.textures.size();
	const size_t samplersBefore = state.samplers.size();

	GraphicObjectNode* volumeNode = volInfo->createNode(GraphicObjectTypes::OriginalVolume, 0, image.data());
	renderer->attachToRootScene(volumeNode, Renderer::Section::Main, 0);

	// One 3D texture and one linear sampler per channel
	CHECK_EQ(state.textures.size(), texturesBefore + numChannels);
	CHECK_EQ(state.samplers.size(), samplersBefore + numChannels);

	std::shared_ptr<VolumeParams> params = volInfo->getParams(GraphicObjectTypes::OriginalVolume);
	REQUIRE(params != nullptr);
	params->setTransferFunction(0, Vec<float>(0.1f, 0.2f, 0.3f));
	params->setTransferFunction(1, Vec<float>(0.4f, 0.5f, 0.6f));
	params->setRange(1, Vec<float>(0.25f, 0.75f, 0.0f));
	params->setColor(1, Vec<float>(0.0f, 0.5f, 1.0f), 0.8f);
	params->setLightOn(true);
	params->setAttenuationOn(true);

	renderer->renderAll(TargetChains::Screen);

	const DrawRecord* draw = state.findDraw("ViewAlignedVS_PT");
	REQUIRE(draw != nullptr);
	CHECK_EQ(draw->pixelEntry, std::string("ViewAlignedVolumePS"));
	CHECK_EQ(draw->stride, uint32_t(24));
	CHECK(draw->indexCount > 0);
	CHECK_EQ(draw->indexCount % 6, uint32_t(0));		// whole view-aligned quads

	// The pixel shader was specialized for the channel count
	REQUIRE(state.pixelShaders.count(draw->pixelShader.id) == 1);
	CHECK_EQ(state.pixelShaders[draw->pixelShader.id].source, std::string("Texture3D g_txDiffuse[2] : register( t0 );\n"));

	// Each channel's texture is bound to its own slot, with the right voxels
	REQUIRE(draw->textures.size() == size_t(numChannels));
	REQUIRE(draw->samplers.size() == size_t(numChannels));
	CHECK(draw->textures[0] != draw->textures[1]);

	for ( int c = 0; c < numChannels; ++c )
	{
		REQUIRE(state.textures.count(draw->textures[c].id) == 1);
		const MockTexture& texture = state.textures[draw->textures[c].id];

		CHECK(texture.format == GpuTextureFormat::R8Unorm);
		CHECK_EQ(texture.width, uint32_t(4));
		CHECK_EQ(texture.height, uint32_t(3));
		CHECK_EQ(texture.depth, uint32_t(2));
		CHECK_EQ(texture.rowPitch, uint32_t(4));
		CHECK_EQ(texture.slicePitch, uint32_t(12));

		REQUIRE(texture.data.size() == voxels);
		CHECK(std::memcmp(texture.data.data(), image.data() + c * voxels, voxels) == 0);

		REQUIRE(state.samplers.count(draw->samplers[c].id) == 1);
		CHECK(state.samplers[draw->samplers[c].id] == GpuFilterMode::Linear);
	}

	// flags, then per-channel transfer functions, ranges and colors, then the
	// three gradient sample directions: 16 + 3 * 2 * 16 + 3 * 16 bytes
	REQUIRE(draw->pixelConsts.size() == 160);
	checkFloat4(draw->pixelConsts, 0, 1.0f, 1.0f, 0.0f, 0.0f);

	checkFloat4(draw->pixelConsts, 16, 0.1f, 0.2f, 0.3f, 0.0f);		// transferFunctions[0]
	checkFloat4(draw->pixelConsts, 32, 0.4f, 0.5f, 0.6f, 0.0f);		// transferFunctions[1]
	checkFloat4(draw->pixelConsts, 48, 0.0f, 1.0f, 0.0f, 0.0f);		// ranges[0] (default)
	checkFloat4(draw->pixelConsts, 64, 0.25f, 0.75f, 0.0f, 0.0f);	// ranges[1]
	checkFloat4(draw->pixelConsts, 80, 1.0f, 0.0f, 0.0f, 1.0f);		// channelColors[0] (default red)
	checkFloat4(draw->pixelConsts, 96, 0.0f, 0.5f, 1.0f, 0.8f);		// channelColors[1]

	// The gradient directions are set from the node's transform each frame:
	// one texel along each axis, so none of them is zero
	for ( size_t dir = 0; dir < 3; ++dir )
	{
		const size_t base = 112 + 16 * dir;
		const float lengthSq = floatAt(draw->pixelConsts, base) * floatAt(draw->pixelConsts, base)
			+ floatAt(draw->pixelConsts, base + 4) * floatAt(draw->pixelConsts, base + 4)
			+ floatAt(draw->pixelConsts, base + 8) * floatAt(draw->pixelConsts, base + 8);
		CHECK(lengthSq > 0.0f);
		CHECK_EQ(floatAt(draw->pixelConsts, base + 12), 0.0f);
	}

	// Volumes render solid, unculled and depth tested
	REQUIRE(state.rasterStates.count(draw->rasterState.id) == 1);
	CHECK(!state.rasterStates[draw->rasterState.id].wireframe);
	CHECK(state.rasterStates[draw->rasterState.id].cullMode == GpuCullMode::None);
	REQUIRE(state.depthStates.count(draw->depthState.id) == 1);
	CHECK(state.depthStates[draw->depthState.id]);

	// The text overlay drawn afterwards rebinds slot 0 to the font atlas
	const DrawRecord* textDraw = state.findDraw("TextQuadVS_PTCC");
	REQUIRE(textDraw != nullptr);
	REQUIRE(textDraw->textures.size() >= 1);
	CHECK(textDraw->textures[0] != draw->textures[0]);
	CHECK_EQ(state.textures[textDraw->textures[0].id].depth, uint32_t(0));

	// Reloading the volume releases the old textures, samplers and parameters
	const size_t constBuffers = state.countBuffers(GpuBufferUsage::Constant);
	params.reset();
	renderer->removeSceneObjects(GraphicObjectTypes::OriginalVolume);
	CHECK_EQ(state.textures.size(), texturesBefore);
	CHECK_EQ(state.samplers.size(), samplersBefore);

	renderer->initVolumeInfo(1, 1, dims, Vec<float>(1.0f, 1.0f, 1.0f), false);
	CHECK_EQ(state.countBuffers(GpuBufferUsage::Constant), constBuffers - 1);

	CHECK_EQ(state.badDestroys, 0);
	CHECK_EQ(state.badHandleUses, 0);
}

TEST_CASE(MaterialRhi, UnattachedTextureSlotsBindEmptyHandles)
{
	ViewerFixture fixture;
	MockState& state = *fixture.state;
	Renderer* renderer = fixture.renderer();

	const Vec<size_t> dims(2, 2, 2);
	renderer->initVolumeInfo(1, 2, dims, Vec<float>(1.0f, 1.0f, 1.0f), false);

	// A volume node created without image data has nothing in its texture slots yet
	const size_t texturesBefore = state.textures.size();
	GraphicObjectNode* volumeNode = renderer->getVolumeInfo()->createNode(GraphicObjectTypes::OriginalVolume, 0);
	renderer->attachToRootScene(volumeNode, Renderer::Section::Main, 0);
	CHECK_EQ(state.textures.size(), texturesBefore);

	renderer->renderAll(TargetChains::Screen);

	const DrawRecord* draw = state.findDraw("ViewAlignedVS_PT");
	REQUIRE(draw != nullptr);
	REQUIRE(draw->textures.size() == 2);
	CHECK(!draw->textures[0]);
	CHECK(!draw->textures[1]);
	CHECK(!draw->samplers[0]);
	CHECK(!draw->samplers[1]);

	CHECK_EQ(state.badHandleUses, 0);
}

//////////////////////////////////////////////////////////////////////////
// Backend metadata and the built-in font
//////////////////////////////////////////////////////////////////////////

namespace
{
	// A mock backend with its own shading language
	class MockMetalLikeDevice : public MockGpuDevice
	{
	public:
		using MockGpuDevice::MockGpuDevice;

		const char* backendName() const override { return "MockMetal"; }
		const char* shaderExtension() const override { return ".mockmetal"; }
	};

	// Newest texture the mock was asked to create
	const MockTexture* lastTexture(const MockState& state)
	{
		return state.textures.empty() ? nullptr : &state.textures.rbegin()->second;
	}

	// The built-in bitmap font came out as a usable atlas
	void checkBuiltinFontAtlas(const MockState& state, TextAtlasTexture& textAtlas, int textHeight)
	{
		const MockTexture* atlas = lastTexture(state);
		REQUIRE(atlas != nullptr);
		CHECK(atlas->format == GpuTextureFormat::R8Unorm);
		CHECK_EQ(atlas->depth, uint32_t(0));
		REQUIRE(atlas->width > 0);
		REQUIRE(atlas->height > 0);
		CHECK_EQ(atlas->rowPitch, atlas->width);
		REQUIRE(atlas->data.size() == size_t(atlas->width) * atlas->height);

		// Monochrome glyphs: some ink, and nothing but full or no coverage
		size_t inkPixels = 0;
		size_t grayPixels = 0;
		for ( uint8_t texel : atlas->data )
		{
			inkPixels += (texel == 255) ? 1 : 0;
			grayPixels += (texel != 0 && texel != 255) ? 1 : 0;
		}
		CHECK(inkPixels > 0);
		CHECK_EQ(grayPixels, size_t(0));

		// 8x8 glyphs magnified by a whole number to (at most) the text height
		const float glyphPx = float(8 * std::max(1, textHeight / 8));

		// Every printable character has a quad that lies inside the atlas and
		// advances the cursor by one (monospace) cell
		for ( int c = 33; c <= 126; ++c )
		{
			Vec<float> cursor(100.0f, 50.0f, 0.0f);
			Vec<float> pos[4];
			Vec<float> uv[4];
			REQUIRE(textAtlas.getCharQuad(c, cursor, pos, uv));

			CHECK_NEAR(cursor.x, 100.0f + glyphPx, 1e-4);
			CHECK_NEAR(cursor.y, 50.0f, 1e-4);

			// Quad corners: top-left, bottom-left, bottom-right, top-right
			CHECK_NEAR(pos[2].x - pos[0].x, glyphPx, 1e-4);
			CHECK_NEAR(pos[2].y - pos[0].y, glyphPx, 1e-4);
			CHECK_NEAR(pos[0].x, 100.0f, 1e-4);
			CHECK(pos[0].y < 50.0f);		// rises above the baseline
			CHECK(pos[2].y >= 50.0f);		// and reaches (or dips below) it

			CHECK(uv[0].x >= 0.0f && uv[0].y >= 0.0f);
			CHECK(uv[2].x <= 1.0f && uv[2].y <= 1.0f);
			CHECK(uv[2].x > uv[0].x);
			CHECK(uv[2].y > uv[0].y);

			// The quad maps onto exactly glyphPx x glyphPx texels
			CHECK_NEAR((uv[2].x - uv[0].x) * atlas->width, glyphPx, 1e-3);
			CHECK_NEAR((uv[2].y - uv[0].y) * atlas->height, glyphPx, 1e-3);
		}

		// 'A' is not blank: its texels hold ink
		{
			Vec<float> cursor(0.0f, 0.0f, 0.0f);
			Vec<float> pos[4];
			Vec<float> uv[4];
			REQUIRE(textAtlas.getCharQuad('A', cursor, pos, uv));

			const size_t x0 = size_t(uv[0].x * atlas->width + 0.5f);
			const size_t y0 = size_t(uv[0].y * atlas->height + 0.5f);
			const size_t x1 = size_t(uv[2].x * atlas->width + 0.5f);
			const size_t y1 = size_t(uv[2].y * atlas->height + 0.5f);
			REQUIRE(x1 <= atlas->width);
			REQUIRE(y1 <= atlas->height);

			size_t glyphInk = 0;
			for ( size_t y = y0; y < y1; ++y )
			{
				for ( size_t x = x0; x < x1; ++x )
					glyphInk += (atlas->data[y * atlas->width + x] != 0) ? 1 : 0;
			}
			CHECK(glyphInk > 0);
		}

		// Characters outside of the baked range have no quad
		{
			Vec<float> cursor(0.0f, 0.0f, 0.0f);
			Vec<float> pos[4];
			Vec<float> uv[4];
			CHECK(!textAtlas.getCharQuad(' ', cursor, pos, uv));
			CHECK(!textAtlas.getCharQuad(127, cursor, pos, uv));
			CHECK_EQ(cursor.x, 0.0f);
		}

		// White space moves the cursor: a space advances, a newline starts a new line
		{
			Vec<float> cursor(10.0f, 20.0f, 0.0f);
			CHECK(textAtlas.getWhitespaceOffset(' ', 10.0f, cursor));
			CHECK(cursor.x > 10.0f);
			CHECK_EQ(cursor.y, 20.0f);

			CHECK(textAtlas.getWhitespaceOffset('\n', 10.0f, cursor));
			CHECK_EQ(cursor.x, 10.0f);
			CHECK(cursor.y > 20.0f);

			CHECK(!textAtlas.getWhitespaceOffset('A', 10.0f, cursor));
		}
	}
}

TEST_CASE(RendererRhi, ReportsTheBackendNameOfItsDevice)
{
	ShaderDir shaders;
	std::shared_ptr<MockState> state = std::make_shared<MockState>();

	Renderer renderer(nullptr, std::make_unique<MockGpuDevice>(state));
	CHECK_EQ(renderer.getBackendName(), std::string("Mock"));
	CHECK_EQ(std::string(renderer.getDevice()->shaderExtension()), std::string(".hlsl"));

	REQUIRE(renderer.init(shaders.path(), testViewport) == 0);
	CHECK_EQ(renderer.getBackendName(), std::string("Mock"));

	// No device, no name (the platform default is only created by init())
	Renderer deviceless;
	CHECK_EQ(deviceless.getBackendName(), std::string());
}

TEST_CASE(ShaderRegistry, ShadersAreLoadedWithTheDeviceShaderExtension)
{
	ShaderDir shaders;
	std::shared_ptr<MockState> state = std::make_shared<MockState>();

	// The same shader names, in the device's own shading language
	const std::filesystem::path shaderDir = std::filesystem::path(shaders.path()) / "Shaders";
	auto writeSource = [&shaderDir](const std::string& fileName, const std::string& text)
	{
		std::ofstream file(shaderDir / fileName, std::ios::binary | std::ios::trunc);
		file << text;
	};

	for ( const char* name : {"Fallback", "StaticColorShader", "TextShader", "ViewAlignedVS", "ViewAlignedVolumePS"} )
		writeSource(std::string(name) + ".mockmetal", std::string("// mockmetal ") + name + "\n");

	Renderer renderer(nullptr, std::make_unique<MockMetalLikeDevice>(state));
	REQUIRE(renderer.init(shaders.path(), testViewport) == 0);
	CHECK_EQ(renderer.getBackendName(), std::string("MockMetal"));

	// Nothing was read from the .hlsl files sitting next to them
	REQUIRE(state->vertexShaders.size() > 0);
	for ( const auto& it : state->vertexShaders )
	{
		const bool isText = (it.second.entryPoint == "TextQuadVS_PTCC");
		CHECK_EQ(it.second.source, std::string(isText ? "// mockmetal TextShader\n" : "// mockmetal Fallback\n"));
	}

	REQUIRE(state->pixelShaders.size() > 0);
	for ( const auto& it : state->pixelShaders )
	{
		const bool isText = (it.second.entryPoint == "TextQuadPS");
		CHECK_EQ(it.second.source, std::string(isText ? "// mockmetal TextShader\n" : "// mockmetal Fallback\n"));
	}

	// Hot reload watches the same files
	const int polyVs = renderer.registerVertexShader("StaticColorShader", "StaticColorVS_PNC", VertexLayout(VertexLayout::Types::PNC));
	CHECK(polyVs >= 0);
	CHECK_EQ(renderer.updateRegisteredShaders(), 0);

	const std::filesystem::path edited = shaderDir / "StaticColorShader.mockmetal";
	writeSource("StaticColorShader.mockmetal", "// mockmetal edited\n");
	std::filesystem::last_write_time(edited, std::filesystem::last_write_time(edited) + std::chrono::seconds(30));
	CHECK(renderer.updateRegisteredShaders() != 0);

	bool foundEdited = false;
	for ( const auto& it : state->vertexShaders )
		foundEdited = foundEdited || (it.second.entryPoint == "StaticColorVS_PNC" && it.second.source == "// mockmetal edited\n");
	CHECK(foundEdited);

	// Editing the .hlsl twin changes nothing for this device
	shaders.touchShader("StaticColorShader");
	shaders.touchShader("Fallback");
	CHECK_EQ(renderer.updateRegisteredShaders(), 0);

	CHECK_EQ(state->badHandleUses, 0);
}

TEST_CASE(TextAtlas, MissingFontFallsBackToTheBuiltinBitmapFont)
{
	RendererFixture fixture;
	MockState& state = *fixture.state;

	const size_t texturesBefore = state.textures.size();
	const size_t samplersBefore = state.samplers.size();
	{
		// No such file: the atlas must still come up, from the built-in font
		const int textHeight = 20;
		TextAtlasTexture textAtlas(fixture.renderer.get(), "__nonexistent_font__.ttf", textHeight, 33, 127 - 33);

		CHECK_EQ(state.textures.size(), texturesBefore + 1);
		CHECK_EQ(state.samplers.size(), samplersBefore + 1);
		// The GPU handles are reachable through the Texture interface materials use
		Texture& asTexture = textAtlas;
		CHECK(bool(asTexture.getTexture()));
		CHECK(bool(asTexture.getSampler()));

		checkBuiltinFontAtlas(state, textAtlas, textHeight);
	}

	// The atlas gave back its texture and sampler
	CHECK_EQ(state.textures.size(), texturesBefore);
	CHECK_EQ(state.samplers.size(), samplersBefore);
	CHECK_EQ(state.badDestroys, 0);
}

TEST_CASE(TextAtlas, UnusableFontFilesAndOddSizesFallBackToo)
{
	RendererFixture fixture;
	MockState& state = *fixture.state;

	// A file that exists but is not a font
	const std::filesystem::path bogusFont = std::filesystem::path(fixture.shaders.path()) / "not_a_font.ttf";
	{
		std::ofstream file(bogusFont, std::ios::binary | std::ios::trunc);
		file << "This is definitely not a TrueType font, just some text that is long enough to be read as a header.";
	}

	{
		TextAtlasTexture textAtlas(fixture.renderer.get(), bogusFont.string(), 20, 33, 127 - 33);
		checkBuiltinFontAtlas(state, textAtlas, 20);
	}

	// An empty path, and text heights that are not a multiple of the glyph size
	for ( int textHeight : {1, 8, 13, 16, 33} )
	{
		TextAtlasTexture textAtlas(fixture.renderer.get(), "", textHeight, 33, 127 - 33);
		checkBuiltinFontAtlas(state, textAtlas, textHeight);
	}

	CHECK_EQ(state.badDestroys, 0);
	CHECK_EQ(state.badHandleUses, 0);
}

TEST_CASE(TextAtlas, RendererInitNeverNeedsASystemFont)
{
	// Whatever fonts this machine has (CI images often have none), the text
	// overlay comes up and draws.
	ViewerFixture fixture;
	MockState& state = *fixture.state;

	REQUIRE(state.textures.size() == 1);
	const MockTexture& atlas = state.textures.begin()->second;
	CHECK(atlas.width > 0);
	CHECK(atlas.height > 0);

	size_t inkPixels = 0;
	for ( uint8_t texel : atlas.data )
		inkPixels += (texel != 0) ? 1 : 0;
	CHECK(inkPixels > 0);

	fixture.renderer()->renderAll(TargetChains::Screen);
	CHECK(state.findDraw("TextQuadVS_PTCC") != nullptr);
	CHECK_EQ(state.badHandleUses, 0);
}
