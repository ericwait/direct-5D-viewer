////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

// Metal implementation of IGpuDevice. Compiled as Objective-C++ with ARC
// (-fobjc-arc), so every Metal object below is a strong reference that is
// released when its entry is erased or the device is destroyed.
//
// How the immediate-style IGpuDevice commands map onto Metal:
//
//  - Commands are recorded into one MTLCommandBuffer at a time. A render
//    command encoder (one render pass) is opened lazily by the first draw after
//    the targets were bound, and closed before anything that cannot happen
//    inside a pass: switching targets, clearing a bound target, reading back,
//    presenting, flushing.
//  - A clear is remembered on its target and becomes the load action of the
//    next pass that renders to it, so a depth clear in the middle of a frame
//    simply splits the frame into two passes.
//  - Metal draws are deferred until the command buffer is committed, while the
//    renderer rewrites its constant buffers before every draw. Constant buffers
//    are therefore kept as plain bytes and copied into the command stream at
//    each draw, and a vertex buffer that a draw still on its way through the
//    GPU refers to is replaced (not overwritten) on its next update.
//  - The command buffer is committed by presentSwapChain(), and committed and
//    waited for by readbackRenderTarget() and flush().
//
// Clip space matches Direct3D (y up, depth in [0, 1], see D3d/EigenHelpers.h),
// as do the framebuffer and texture origins (top-left), so the renderer's
// transforms are used unchanged.

#include "Rhi/MetalDevice.h"

#ifdef __APPLE__

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <set>
#include <tuple>
#include <unordered_map>

namespace
{
	// Vertex stage buffer table: constants first, then the vertex stream
	const NSUInteger vertexConstantSlot = 0;
	const NSUInteger vertexStreamSlot = 1;

	// Fragment stage buffer table (the slot mirrors HLSL register b1)
	const NSUInteger pixelConstantSlot = 1;

	// Texture / sampler slots tracked per stage (the sampler table is the smaller one)
	const uint32_t maxTextureSlots = 16;

	// Largest constant block that can be copied inline into a command buffer
	const size_t maxInlineConstantBytes = 4096;

	const MTLPixelFormat depthTargetFormat = MTLPixelFormatDepth32Float;

	// Resource creation reports failure through an empty handle; the reason is
	// only available here, so leave it on stderr for diagnosis.
	void logFailure(const std::string& what)
	{
		std::fprintf(stderr, "MetalDevice: %s\n", what.c_str());
	}

	std::string describeError(NSError* error)
	{
		if ( error == nil )
			return "unknown error";

		NSString* text = error.localizedDescription;
		const char* utf8 = (text != nil) ? text.UTF8String : nullptr;

		return (utf8 != nullptr) ? std::string(utf8) : std::string("unknown error");
	}

	MTLPixelFormat toMetalFormat(id<MTLDevice> device, GpuTextureFormat format)
	{
		switch ( format )
		{
		case GpuTextureFormat::R8Unorm:			return MTLPixelFormatR8Unorm;
		case GpuTextureFormat::R16Unorm:		return MTLPixelFormatR16Unorm;
		case GpuTextureFormat::R32Float:		return MTLPixelFormatR32Float;
		case GpuTextureFormat::RGBA8Unorm:		return MTLPixelFormatRGBA8Unorm;
		case GpuTextureFormat::BGRA8Unorm:		return MTLPixelFormatBGRA8Unorm;
		case GpuTextureFormat::D24UnormS8Uint:
			// 24-bit depth only exists on some (non Apple silicon) GPUs
			return device.isDepth24Stencil8PixelFormatSupported ? MTLPixelFormatDepth24Unorm_Stencil8 : MTLPixelFormatDepth32Float_Stencil8;
		}

		return MTLPixelFormatInvalid;
	}

	bool isDepthFormat(GpuTextureFormat format)
	{
		return format == GpuTextureFormat::D24UnormS8Uint;
	}

	MTLVertexFormat toFloatVectorFormat(uint32_t floatCount)
	{
		switch ( floatCount )
		{
		case 1:	return MTLVertexFormatFloat;
		case 2:	return MTLVertexFormatFloat2;
		case 3:	return MTLVertexFormatFloat3;
		case 4:	return MTLVertexFormatFloat4;
		}

		return MTLVertexFormatInvalid;
	}

	// The [[attribute(n)]] index that the .metal shaders use for a semantic, or
	// -1 for a semantic they do not know.
	int attributeIndexForSemantic(const char* semantic, uint32_t semanticIndex)
	{
		if ( semantic == nullptr )
			return -1;

		if ( std::strcmp(semantic, "POSITION") == 0 && semanticIndex == 0 )
			return 0;

		if ( std::strcmp(semantic, "NORMAL") == 0 && semanticIndex == 0 )
			return 1;

		if ( std::strcmp(semantic, "TEXCOORD") == 0 && semanticIndex == 0 )
			return 2;

		if ( std::strcmp(semantic, "COLOR") == 0 && semanticIndex < 2 )
			return 3 + static_cast<int>(semanticIndex);

		return -1;
	}

	// Storage for a texture that the CPU writes or reads directly. Shared memory
	// where the GPU has it (Apple silicon); otherwise a managed texture, whose
	// GPU copy has to be synchronized before it is read back.
	MTLStorageMode cpuVisibleTextureStorage(id<MTLDevice> device)
	{
		if ( @available(macOS 10.15, *) )
		{
			if ( device.hasUnifiedMemory )
				return MTLStorageModeShared;
		}

		return MTLStorageModeManaged;
	}
}

//////////////////////////////////////////////////////////////////////////
// Device state
//////////////////////////////////////////////////////////////////////////

struct MetalDevice::Impl
{
	struct BufferEntry
	{
		GpuBufferUsage usage = GpuBufferUsage::Vertex;
		GpuBufferAccess access = GpuBufferAccess::Default;
		size_t byteSize = 0;

		// Vertex and index buffers
		id<MTLBuffer> buffer = nil;
		// Serial of the last command buffer with a draw that reads this buffer
		uint64_t lastDrawSerial = 0;

		// Constant buffers: plain bytes, copied into the command stream per draw
		std::vector<uint8_t> constants;
	};

	struct RenderTargetEntry
	{
		// Offscreen targets (readback targets and windowless swap chains)
		id<MTLTexture> texture = nil;

		// Window swap chains: the layer, and the drawable of the frame in progress
		CAMetalLayer* layer = nil;
		id<CAMetalDrawable> drawable = nil;

		uint32_t width = 0;
		uint32_t height = 0;
		GpuTextureFormat format = GpuTextureFormat::RGBA8Unorm;
		MTLPixelFormat pixelFormat = MTLPixelFormatInvalid;

		bool readback = false;
		// Back-buffer targets live and die with their swap chain
		bool ownedBySwapChain = false;

		// A requested clear, carried out by the next pass that renders here
		bool clearPending = false;
		MTLClearColor clearColor = MTLClearColorMake(0.0, 0.0, 0.0, 0.0);
	};

	struct DepthTargetEntry
	{
		id<MTLTexture> texture = nil;

		bool clearPending = false;
		double clearDepth = 1.0;
	};

	struct SwapChainEntry
	{
		GpuRenderTargetHandle renderTarget;
	};

	struct VertexShaderEntry
	{
		id<MTLFunction> function = nil;
		MTLVertexDescriptor* vertexDescriptor = nil;
	};

	struct RasterState
	{
		bool wireframe = false;
		GpuCullMode cullMode = GpuCullMode::None;
	};

	// (vertex shader, pixel shader, color format, depth format)
	using PipelineKey = std::tuple<uint32_t, uint32_t, NSUInteger, NSUInteger>;

	uint32_t newId() { return nextId++; }

	// Ids are unique across every resource type and never reused
	uint32_t nextId = 1;

	id<MTLDevice> device = nil;
	id<MTLCommandQueue> commandQueue = nil;

	std::unordered_map<uint32_t, BufferEntry> buffers;
	std::unordered_map<uint32_t, id<MTLTexture>> textures;
	std::unordered_map<uint32_t, id<MTLSamplerState>> samplers;
	std::unordered_map<uint32_t, RenderTargetEntry> renderTargets;
	std::unordered_map<uint32_t, DepthTargetEntry> depthTargets;
	std::unordered_map<uint32_t, SwapChainEntry> swapChains;
	std::unordered_map<uint32_t, VertexShaderEntry> vertexShaders;
	std::unordered_map<uint32_t, id<MTLFunction>> pixelShaders;

	// Pipeline state objects by handle id, and the cache from their creation
	// flags to that id
	std::unordered_map<uint32_t, RasterState> rasterStates;
	std::unordered_map<uint32_t, id<MTLDepthStencilState>> depthStencilStates;
	std::unordered_map<uint32_t, uint32_t> rasterStateCache;
	std::unordered_map<uint32_t, uint32_t> depthStencilStateCache;

	// Used while no depth-stencil state is bound (Direct3D's default: less-equal
	// here, to match what the renderer always asks for)
	id<MTLDepthStencilState> defaultDepthStencilState = nil;

	// Render pipelines are built on first use and owned by the device
	std::map<PipelineKey, id<MTLRenderPipelineState>> pipelines;
	std::set<PipelineKey> failedPipelines;

	// The most recently compiled shader source: every entry point of a file is
	// compiled from the same text, one after the other
	std::string cachedLibrarySource;
	id<MTLLibrary> cachedLibrary = nil;

	// Command buffers are numbered in the order they are committed. A buffer
	// whose last draw belongs to a command buffer the GPU has not finished yet
	// must not be overwritten. The completed serial is advanced from Metal's
	// completion callback (another thread), and is shared with that callback
	// because it can outlive the device.
	uint64_t recordingSerial = 1;
	std::shared_ptr<std::atomic<uint64_t>> completedSerial = std::make_shared<std::atomic<uint64_t>>(0);

	// Commands recorded since the last commit, and the pass in progress
	id<MTLCommandBuffer> commandBuffer = nil;
	id<MTLRenderCommandEncoder> encoder = nil;
	MTLPixelFormat passColorFormat = MTLPixelFormatInvalid;
	MTLPixelFormat passDepthFormat = MTLPixelFormatInvalid;

	// Currently bound pipeline
	GpuRenderTargetHandle boundRenderTarget;
	GpuDepthTargetHandle boundDepthTarget;
	GpuVertexShaderHandle boundVertexShader;
	GpuBufferHandle boundVertexConsts;
	GpuPixelShaderHandle boundPixelShader;
	GpuBufferHandle boundPixelConsts;
	GpuTextureHandle boundTextures[maxTextureSlots];
	GpuSamplerHandle boundSamplers[maxTextureSlots];
	GpuRasterStateHandle boundRasterState;
	GpuDepthStateHandle boundDepthState;
	GpuBufferHandle boundVertexBuffer;
	GpuBufferHandle boundIndexBuffer;

	bool viewportSet = false;
	MTLViewport viewport = {0.0, 0.0, 0.0, 0.0, 0.0, 1.0};

	// Helpers /////////////////////////////////////////////////////////////////

	RenderTargetEntry* findRenderTarget(GpuRenderTargetHandle rt)
	{
		auto it = renderTargets.find(rt.id);
		return (it != renderTargets.end()) ? &it->second : nullptr;
	}

	DepthTargetEntry* findDepthTarget(GpuDepthTargetHandle dt)
	{
		auto it = depthTargets.find(dt.id);
		return (it != depthTargets.end()) ? &it->second : nullptr;
	}

	BufferEntry* findBuffer(GpuBufferHandle buf)
	{
		auto it = buffers.find(buf.id);
		return (it != buffers.end()) ? &it->second : nullptr;
	}

	static void advanceTo(std::atomic<uint64_t>& counter, uint64_t value)
	{
		uint64_t current = counter.load();
		while ( current < value && !counter.compare_exchange_weak(current, value) )
		{}
	}

	// True while a recorded or still executing draw reads the buffer's contents
	bool isInUseByDraw(const BufferEntry& entry) const
	{
		return entry.lastDrawSerial > completedSerial->load();
	}

	id<MTLCommandBuffer> currentCommandBuffer()
	{
		if ( commandBuffer == nil )
			commandBuffer = [commandQueue commandBuffer];

		return commandBuffer;
	}

	id<MTLTexture> newColorTarget(uint32_t width, uint32_t height, MTLPixelFormat pixelFormat, MTLStorageMode storageMode)
	{
		MTLTextureDescriptor* desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:pixelFormat
			width:std::max<uint32_t>(width, 1) height:std::max<uint32_t>(height, 1) mipmapped:NO];
		desc.usage = MTLTextureUsageRenderTarget;
		desc.storageMode = storageMode;

		return [device newTextureWithDescriptor:desc];
	}

	// Opens the render pass on the bound targets if none is open. Returns false
	// when there is nothing to render to (no target, or no drawable right now).
	bool beginPass()
	{
		if ( encoder != nil )
			return true;

		if ( device == nil )
			return false;

		RenderTargetEntry* target = findRenderTarget(boundRenderTarget);
		if ( target == nullptr )
			return false;

		id<MTLTexture> colorTexture = target->texture;
		if ( target->layer != nil )
		{
			// One drawable per frame: it is kept until it is presented
			if ( target->drawable == nil )
				target->drawable = [target->layer nextDrawable];

			if ( target->drawable == nil )
				return false;

			colorTexture = target->drawable.texture;
		}

		if ( colorTexture == nil )
			return false;

		MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
		pass.colorAttachments[0].texture = colorTexture;
		pass.colorAttachments[0].loadAction = target->clearPending ? MTLLoadActionClear : MTLLoadActionLoad;
		pass.colorAttachments[0].clearColor = target->clearColor;
		pass.colorAttachments[0].storeAction = MTLStoreActionStore;
		target->clearPending = false;

		// Depth is optional, and unusable if it does not cover the color target
		passDepthFormat = MTLPixelFormatInvalid;
		DepthTargetEntry* depth = findDepthTarget(boundDepthTarget);
		if ( depth != nullptr && depth->texture != nil
			&& depth->texture.width == colorTexture.width && depth->texture.height == colorTexture.height )
		{
			pass.depthAttachment.texture = depth->texture;
			pass.depthAttachment.loadAction = depth->clearPending ? MTLLoadActionClear : MTLLoadActionLoad;
			pass.depthAttachment.clearDepth = depth->clearDepth;
			pass.depthAttachment.storeAction = MTLStoreActionStore;
			depth->clearPending = false;

			passDepthFormat = depth->texture.pixelFormat;
		}

		passColorFormat = colorTexture.pixelFormat;

		encoder = [currentCommandBuffer() renderCommandEncoderWithDescriptor:pass];

		return encoder != nil;
	}

	void endPass()
	{
		if ( encoder == nil )
			return;

		[encoder endEncoding];
		encoder = nil;
	}

	// Ends the pass on the bound targets. A clear that was requested but not
	// followed by a draw still has to happen, so it gets a pass of its own.
	void finishPass()
	{
		if ( encoder == nil )
		{
			const RenderTargetEntry* target = findRenderTarget(boundRenderTarget);
			const DepthTargetEntry* depth = findDepthTarget(boundDepthTarget);

			const bool clearPending = (target != nullptr) && (target->clearPending || (depth != nullptr && depth->clearPending));
			if ( clearPending )
				beginPass();
		}

		endPass();
	}

	// Clears a target that is not part of the bound pass
	void clearUnboundTarget(RenderTargetEntry& target)
	{
		if ( !target.clearPending || target.texture == nil )
			return;

		MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
		pass.colorAttachments[0].texture = target.texture;
		pass.colorAttachments[0].loadAction = MTLLoadActionClear;
		pass.colorAttachments[0].clearColor = target.clearColor;
		pass.colorAttachments[0].storeAction = MTLStoreActionStore;

		id<MTLRenderCommandEncoder> clearEncoder = [currentCommandBuffer() renderCommandEncoderWithDescriptor:pass];
		[clearEncoder endEncoding];

		target.clearPending = false;
	}

	// Submits everything recorded so far; optionally blocks until the GPU is done
	bool commit(bool waitUntilCompleted)
	{
		endPass();

		if ( commandBuffer == nil )
			return true;

		id<MTLCommandBuffer> submitted = commandBuffer;
		commandBuffer = nil;

		// Whatever these draws read may be overwritten again once they have run
		const uint64_t serial = recordingSerial++;
		std::shared_ptr<std::atomic<uint64_t>> completed = completedSerial;
		[submitted addCompletedHandler:^(id<MTLCommandBuffer>)
		{
			advanceTo(*completed, serial);
		}];

		[submitted commit];

		if ( !waitUntilCompleted )
			return true;

		[submitted waitUntilCompleted];
		advanceTo(*completedSerial, serial);

		if ( submitted.status == MTLCommandBufferStatusError )
		{
			logFailure("command buffer failed: " + describeError(submitted.error));
			return false;
		}

		return true;
	}

	void unbindAll()
	{
		boundRenderTarget = GpuRenderTargetHandle();
		boundDepthTarget = GpuDepthTargetHandle();
		boundVertexShader = GpuVertexShaderHandle();
		boundVertexConsts = GpuBufferHandle();
		boundPixelShader = GpuPixelShaderHandle();
		boundPixelConsts = GpuBufferHandle();
		boundRasterState = GpuRasterStateHandle();
		boundDepthState = GpuDepthStateHandle();
		boundVertexBuffer = GpuBufferHandle();
		boundIndexBuffer = GpuBufferHandle();

		for ( uint32_t i = 0; i < maxTextureSlots; ++i )
		{
			boundTextures[i] = GpuTextureHandle();
			boundSamplers[i] = GpuSamplerHandle();
		}

		viewportSet = false;
	}

	// Compiles (or reuses) the library for a shader source. Returns nil and
	// fills errorOut with the compiler's diagnostics on failure.
	id<MTLLibrary> libraryForSource(const std::string& source, std::string& errorOut)
	{
		if ( cachedLibrary != nil && source == cachedLibrarySource )
			return cachedLibrary;

		if ( source.empty() )
		{
			errorOut = "The shader source is empty (missing or unreadable file?)";
			return nil;
		}

		NSString* sourceText = [[NSString alloc] initWithBytes:source.data() length:source.size() encoding:NSUTF8StringEncoding];
		if ( sourceText == nil )
		{
			errorOut = "The shader source is not valid UTF-8";
			return nil;
		}

		NSError* error = nil;
		id<MTLLibrary> library = [device newLibraryWithSource:sourceText options:nil error:&error];
		if ( library == nil )
		{
			errorOut = describeError(error);
			return nil;
		}

		// (A library can come back together with an error that only holds warnings)
		cachedLibrarySource = source;
		cachedLibrary = library;

		return library;
	}

	id<MTLFunction> compileFunction(const std::string& source, const std::string& entryPoint, MTLFunctionType expectedType, std::string& errorOut)
	{
		if ( device == nil )
		{
			errorOut = "Device is not initialized";
			return nil;
		}

		id<MTLLibrary> library = libraryForSource(source, errorOut);
		if ( library == nil )
			return nil;

		NSString* name = [NSString stringWithUTF8String:entryPoint.c_str()];
		id<MTLFunction> function = (name != nil) ? [library newFunctionWithName:name] : nil;
		if ( function == nil )
		{
			errorOut = "Entry point '" + entryPoint + "' was not found in the shader source";
			return nil;
		}

		if ( function.functionType != expectedType )
		{
			errorOut = "Entry point '" + entryPoint + "' is not a " + ((expectedType == MTLFunctionTypeVertex) ? "vertex" : "fragment") + " function";
			return nil;
		}

		return function;
	}

	// The render pipeline for the bound shaders on the open pass, or nil
	id<MTLRenderPipelineState> pipelineForPass()
	{
		const PipelineKey key(boundVertexShader.id, boundPixelShader.id, static_cast<NSUInteger>(passColorFormat), static_cast<NSUInteger>(passDepthFormat));

		auto cached = pipelines.find(key);
		if ( cached != pipelines.end() )
			return cached->second;

		// Do not rebuild (or report) a broken shader pair on every draw
		if ( failedPipelines.count(key) > 0 )
			return nil;

		auto vsIt = vertexShaders.find(boundVertexShader.id);
		auto psIt = pixelShaders.find(boundPixelShader.id);
		if ( vsIt == vertexShaders.end() || psIt == pixelShaders.end() )
			return nil;

		MTLRenderPipelineDescriptor* desc = [[MTLRenderPipelineDescriptor alloc] init];
		desc.vertexFunction = vsIt->second.function;
		desc.fragmentFunction = psIt->second;
		desc.vertexDescriptor = vsIt->second.vertexDescriptor;
		desc.depthAttachmentPixelFormat = passDepthFormat;

		// Standard (non-premultiplied) alpha blending, as on every other backend
		MTLRenderPipelineColorAttachmentDescriptor* color = desc.colorAttachments[0];
		color.pixelFormat = passColorFormat;
		color.blendingEnabled = YES;
		color.rgbBlendOperation = MTLBlendOperationAdd;
		color.sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
		color.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
		color.alphaBlendOperation = MTLBlendOperationAdd;
		color.sourceAlphaBlendFactor = MTLBlendFactorSourceAlpha;
		color.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
		color.writeMask = MTLColorWriteMaskAll;

		NSError* error = nil;
		id<MTLRenderPipelineState> pipeline = [device newRenderPipelineStateWithDescriptor:desc error:&error];
		if ( pipeline == nil )
		{
			logFailure("unable to link '" + std::string(vsIt->second.function.name.UTF8String) + "' with '"
				+ std::string(psIt->second.name.UTF8String) + "': " + describeError(error));
			failedPipelines.insert(key);
			return nil;
		}

		pipelines.emplace(key, pipeline);

		return pipeline;
	}

	// Forgets every pipeline built from a shader that is going away
	void dropPipelinesUsing(uint32_t shaderId, bool vertexShader)
	{
		auto usesShader = [shaderId, vertexShader](const PipelineKey& key)
		{
			return (vertexShader ? std::get<0>(key) : std::get<1>(key)) == shaderId;
		};

		for ( auto it = pipelines.begin(); it != pipelines.end(); )
			it = usesShader(it->first) ? pipelines.erase(it) : std::next(it);

		for ( auto it = failedPipelines.begin(); it != failedPipelines.end(); )
			it = usesShader(*it) ? failedPipelines.erase(it) : std::next(it);
	}

	// Binds a constant block for the next draw. The bytes are copied into the
	// command buffer, so later updates do not disturb this draw.
	void bindConstants(GpuBufferHandle handle, bool vertexStage)
	{
		const BufferEntry* entry = findBuffer(handle);
		if ( entry == nullptr || entry->constants.empty() )
			return;

		const std::vector<uint8_t>& bytes = entry->constants;
		if ( bytes.size() <= maxInlineConstantBytes )
		{
			if ( vertexStage )
				[encoder setVertexBytes:bytes.data() length:bytes.size() atIndex:vertexConstantSlot];
			else
				[encoder setFragmentBytes:bytes.data() length:bytes.size() atIndex:pixelConstantSlot];

			return;
		}

		// Too large to inline: snapshot it in a buffer of its own
		id<MTLBuffer> snapshot = [device newBufferWithBytes:bytes.data() length:bytes.size() options:MTLResourceStorageModeShared];
		if ( snapshot == nil )
			return;

		if ( vertexStage )
			[encoder setVertexBuffer:snapshot offset:0 atIndex:vertexConstantSlot];
		else
			[encoder setFragmentBuffer:snapshot offset:0 atIndex:pixelConstantSlot];
	}
};

//////////////////////////////////////////////////////////////////////////
// Lifecycle
//////////////////////////////////////////////////////////////////////////

MetalDevice::MetalDevice()
	: impl(std::make_unique<Impl>())
{}

MetalDevice::~MetalDevice()
{
	@autoreleasepool
	{
		// Let the GPU finish with everything that is about to be released
		if ( impl->device != nil )
			impl->commit(true);

		impl.reset();
	}
}

bool MetalDevice::initialize(std::string& errorOut)
{
	if ( impl->device != nil )
		return true;

	@autoreleasepool
	{
		id<MTLDevice> device = MTLCreateSystemDefaultDevice();
		if ( device == nil )
		{
			// A process without a window server connection can be refused the
			// default device and still be able to enumerate one
			NSArray<id<MTLDevice>>* allDevices = MTLCopyAllDevices();
			device = allDevices.firstObject;
		}

		if ( device == nil )
		{
			errorOut = "No Metal device is available";
			return false;
		}

		id<MTLCommandQueue> commandQueue = [device newCommandQueue];
		if ( commandQueue == nil )
		{
			errorOut = "Unable to create the Metal command queue";
			return false;
		}

		// Depth is always written; without the depth test every fragment passes
		MTLDepthStencilDescriptor* depthDesc = [[MTLDepthStencilDescriptor alloc] init];
		depthDesc.depthCompareFunction = MTLCompareFunctionLessEqual;
		depthDesc.depthWriteEnabled = YES;

		id<MTLDepthStencilState> defaultDepthState = [device newDepthStencilStateWithDescriptor:depthDesc];
		if ( defaultDepthState == nil )
		{
			errorOut = "Unable to create the default depth state";
			return false;
		}

		impl->device = device;
		impl->commandQueue = commandQueue;
		impl->defaultDepthStencilState = defaultDepthState;
	}

	return true;
}

void MetalDevice::flush()
{
	if ( impl->device == nil )
		return;

	@autoreleasepool
	{
		impl->finishPass();
		impl->commit(true);
		impl->unbindAll();
	}
}

//////////////////////////////////////////////////////////////////////////
// Swap chains
//////////////////////////////////////////////////////////////////////////

GpuSwapChainHandle MetalDevice::createSwapChain(void* nativeWindowHandle, uint32_t width, uint32_t height, GpuTextureFormat format)
{
	if ( impl->device == nil )
		return GpuSwapChainHandle();

	@autoreleasepool
	{
		Impl::RenderTargetEntry target;
		target.width = width;
		target.height = height;
		target.format = format;
		target.ownedBySwapChain = true;

		if ( nativeWindowHandle == nullptr )
		{
			// Windowless: an offscreen texture that is never presented
			target.pixelFormat = toMetalFormat(impl->device, format);
			if ( target.pixelFormat == MTLPixelFormatInvalid || isDepthFormat(format) )
			{
				logFailure("unsupported swap chain format");
				return GpuSwapChainHandle();
			}

			target.texture = impl->newColorTarget(width, height, target.pixelFormat, MTLStorageModePrivate);
			if ( target.texture == nil )
			{
				logFailure("unable to create the offscreen swap chain texture");
				return GpuSwapChainHandle();
			}
		}
		else
		{
			// Either the layer itself, or a view that is backed by one. NSView is
			// looked up by name so that D3dLib does not have to link AppKit.
			id nativeObject = (__bridge id)nativeWindowHandle;

			CAMetalLayer* layer = nil;
			if ( [nativeObject isKindOfClass:[CAMetalLayer class]] )
			{
				layer = (CAMetalLayer*)nativeObject;
			}
			else
			{
				Class viewClass = NSClassFromString(@"NSView");
				if ( viewClass != Nil && [nativeObject isKindOfClass:viewClass] )
				{
					id viewLayer = [nativeObject valueForKey:@"layer"];
					if ( [viewLayer isKindOfClass:[CAMetalLayer class]] )
						layer = (CAMetalLayer*)viewLayer;
				}
			}

			if ( layer == nil )
			{
				logFailure("the native window handle must be a CAMetalLayer, or an NSView whose layer is a CAMetalLayer");
				return GpuSwapChainHandle();
			}

			// Layers only present a few formats; 8-bit BGRA is the universal one
			target.pixelFormat = MTLPixelFormatBGRA8Unorm;

			layer.device = impl->device;
			layer.pixelFormat = target.pixelFormat;
			layer.framebufferOnly = YES;
			layer.drawableSize = CGSizeMake(std::max<uint32_t>(width, 1), std::max<uint32_t>(height, 1));

			target.layer = layer;
		}

		Impl::SwapChainEntry entry;
		entry.renderTarget.id = impl->newId();
		impl->renderTargets.emplace(entry.renderTarget.id, target);

		GpuSwapChainHandle handle;
		handle.id = impl->newId();
		impl->swapChains.emplace(handle.id, entry);

		return handle;
	}
}

bool MetalDevice::resizeSwapChain(GpuSwapChainHandle sc, uint32_t width, uint32_t height)
{
	auto scIt = impl->swapChains.find(sc.id);
	if ( scIt == impl->swapChains.end() )
		return false;

	Impl::RenderTargetEntry* target = impl->findRenderTarget(scIt->second.renderTarget);
	if ( target == nullptr )
		return false;

	@autoreleasepool
	{
		// Nothing may still be rendering into the old back buffer
		if ( impl->boundRenderTarget == scIt->second.renderTarget )
			impl->endPass();

		if ( target->layer != nil )
		{
			// A drawable of the old size is of no use anymore
			target->drawable = nil;
			target->layer.drawableSize = CGSizeMake(std::max<uint32_t>(width, 1), std::max<uint32_t>(height, 1));
		}
		else
		{
			// Build the replacement first so that a failure leaves the old texture in place
			id<MTLTexture> resized = impl->newColorTarget(width, height, target->pixelFormat, MTLStorageModePrivate);
			if ( resized == nil )
			{
				logFailure("unable to resize the offscreen swap chain texture");
				return false;
			}

			target->texture = resized;
		}

		target->width = width;
		target->height = height;
	}

	return true;
}

GpuRenderTargetHandle MetalDevice::getSwapChainRenderTarget(GpuSwapChainHandle sc)
{
	auto it = impl->swapChains.find(sc.id);
	if ( it == impl->swapChains.end() )
		return GpuRenderTargetHandle();

	return it->second.renderTarget;
}

void MetalDevice::presentSwapChain(GpuSwapChainHandle sc, uint32_t syncInterval)
{
	auto scIt = impl->swapChains.find(sc.id);
	if ( scIt == impl->swapChains.end() )
		return;

	Impl::RenderTargetEntry* target = impl->findRenderTarget(scIt->second.renderTarget);
	if ( target == nullptr )
		return;

	@autoreleasepool
	{
		// Close the frame's pass. When the back buffer is the bound target this
		// also carries out a clear that no draw followed.
		impl->finishPass();

		if ( target->layer != nil && target->drawable != nil )
		{
			const BOOL displaySync = (syncInterval != 0) ? YES : NO;
			if ( target->layer.displaySyncEnabled != displaySync )
				target->layer.displaySyncEnabled = displaySync;

			[impl->currentCommandBuffer() presentDrawable:target->drawable];
		}

		// The next frame gets a new drawable
		target->drawable = nil;

		// An offscreen swap chain has nothing to present, but its frame is submitted all the same
		impl->commit(false);
	}
}

void MetalDevice::destroySwapChain(GpuSwapChainHandle sc)
{
	auto it = impl->swapChains.find(sc.id);
	if ( it == impl->swapChains.end() )
		return;

	@autoreleasepool
	{
		const GpuRenderTargetHandle backBuffer = it->second.renderTarget;
		if ( impl->boundRenderTarget == backBuffer )
		{
			impl->endPass();
			impl->boundRenderTarget = GpuRenderTargetHandle();
		}

		impl->renderTargets.erase(backBuffer.id);
		impl->swapChains.erase(it);
	}
}

//////////////////////////////////////////////////////////////////////////
// Offscreen readback render targets
//////////////////////////////////////////////////////////////////////////

GpuRenderTargetHandle MetalDevice::createReadbackTarget(uint32_t width, uint32_t height, GpuTextureFormat format)
{
	if ( impl->device == nil )
		return GpuRenderTargetHandle();

	@autoreleasepool
	{
		Impl::RenderTargetEntry entry;
		entry.width = width;
		entry.height = height;
		entry.format = format;
		entry.readback = true;
		entry.pixelFormat = toMetalFormat(impl->device, format);
		if ( entry.pixelFormat == MTLPixelFormatInvalid || isDepthFormat(format) )
		{
			logFailure("unsupported readback target format");
			return GpuRenderTargetHandle();
		}

		// The CPU reads this texture directly, so there is no staging copy
		entry.texture = impl->newColorTarget(width, height, entry.pixelFormat, cpuVisibleTextureStorage(impl->device));
		if ( entry.texture == nil )
		{
			logFailure("unable to create the readback target texture");
			return GpuRenderTargetHandle();
		}

		GpuRenderTargetHandle handle;
		handle.id = impl->newId();
		impl->renderTargets.emplace(handle.id, entry);

		return handle;
	}
}

bool MetalDevice::readbackRenderTarget(GpuRenderTargetHandle rt, std::vector<uint8_t>& outPixels)
{
	Impl::RenderTargetEntry* entry = impl->findRenderTarget(rt);
	if ( entry == nullptr || !entry->readback || entry->texture == nil )
		return false;

	@autoreleasepool
	{
		// Everything drawn so far has to reach the texture first
		impl->finishPass();
		impl->clearUnboundTarget(*entry);

		// A managed texture's CPU copy is only as recent as its last synchronization
		if ( entry->texture.storageMode == MTLStorageModeManaged )
		{
			id<MTLBlitCommandEncoder> blit = [impl->currentCommandBuffer() blitCommandEncoder];
			[blit synchronizeResource:entry->texture];
			[blit endEncoding];
		}

		if ( !impl->commit(true) )
			return false;

		const size_t outPitch = static_cast<size_t>(gpuFormatBytesPerPixel(entry->format)) * entry->width;
		if ( outPitch == 0 || entry->height == 0 )
			return false;

		// Tightly packed rows, top row first (Metal's texture origin is top-left)
		outPixels.resize(outPitch * entry->height);
		[entry->texture getBytes:outPixels.data() bytesPerRow:outPitch
			fromRegion:MTLRegionMake2D(0, 0, entry->width, entry->height) mipmapLevel:0];
	}

	return true;
}

void MetalDevice::destroyRenderTarget(GpuRenderTargetHandle rt)
{
	auto it = impl->renderTargets.find(rt.id);
	if ( it == impl->renderTargets.end() )
		return;

	// Back-buffer targets are destroyed with their swap chain
	if ( it->second.ownedBySwapChain )
		return;

	@autoreleasepool
	{
		if ( impl->boundRenderTarget == rt )
		{
			impl->endPass();
			impl->boundRenderTarget = GpuRenderTargetHandle();
		}

		impl->renderTargets.erase(it);
	}
}

//////////////////////////////////////////////////////////////////////////
// Depth targets
//////////////////////////////////////////////////////////////////////////

GpuDepthTargetHandle MetalDevice::createDepthTarget(uint32_t width, uint32_t height)
{
	if ( impl->device == nil )
		return GpuDepthTargetHandle();

	@autoreleasepool
	{
		MTLTextureDescriptor* desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:depthTargetFormat
			width:std::max<uint32_t>(width, 1) height:std::max<uint32_t>(height, 1) mipmapped:NO];
		desc.usage = MTLTextureUsageRenderTarget;
		desc.storageMode = MTLStorageModePrivate;

		Impl::DepthTargetEntry entry;
		entry.texture = [impl->device newTextureWithDescriptor:desc];
		if ( entry.texture == nil )
		{
			logFailure("unable to create the depth target texture");
			return GpuDepthTargetHandle();
		}

		GpuDepthTargetHandle handle;
		handle.id = impl->newId();
		impl->depthTargets.emplace(handle.id, entry);

		return handle;
	}
}

void MetalDevice::destroyDepthTarget(GpuDepthTargetHandle dt)
{
	auto it = impl->depthTargets.find(dt.id);
	if ( it == impl->depthTargets.end() )
		return;

	@autoreleasepool
	{
		if ( impl->boundDepthTarget == dt )
		{
			impl->endPass();
			impl->boundDepthTarget = GpuDepthTargetHandle();
		}

		impl->depthTargets.erase(it);
	}
}

//////////////////////////////////////////////////////////////////////////
// Buffers
//////////////////////////////////////////////////////////////////////////

GpuBufferHandle MetalDevice::createBuffer(GpuBufferUsage usage, GpuBufferAccess access, size_t byteSize, const void* initData)
{
	if ( impl->device == nil || byteSize == 0 )
		return GpuBufferHandle();

	if ( access == GpuBufferAccess::Immutable && initData == nullptr )
		return GpuBufferHandle();

	Impl::BufferEntry entry;
	entry.usage = usage;
	entry.access = access;
	entry.byteSize = byteSize;

	if ( usage == GpuBufferUsage::Constant )
	{
		entry.constants.assign(byteSize, 0);
		if ( initData != nullptr )
			std::memcpy(entry.constants.data(), initData, byteSize);
	}
	else
	{
		@autoreleasepool
		{
			// Shared storage is CPU-writable on every Mac and needs no synchronization
			if ( initData != nullptr )
				entry.buffer = [impl->device newBufferWithBytes:initData length:byteSize options:MTLResourceStorageModeShared];
			else
				entry.buffer = [impl->device newBufferWithLength:byteSize options:MTLResourceStorageModeShared];
		}

		if ( entry.buffer == nil )
		{
			logFailure("unable to create a buffer");
			return GpuBufferHandle();
		}
	}

	GpuBufferHandle handle;
	handle.id = impl->newId();
	impl->buffers.emplace(handle.id, std::move(entry));

	return handle;
}

void MetalDevice::updateBuffer(GpuBufferHandle buf, const void* data, size_t byteSize)
{
	Impl::BufferEntry* entry = impl->findBuffer(buf);
	if ( entry == nullptr || data == nullptr )
		return;

	// The whole buffer is replaced; a short source is padded with zeros
	const size_t copySize = std::min(byteSize, entry->byteSize);

	if ( entry->usage == GpuBufferUsage::Constant )
	{
		std::memcpy(entry->constants.data(), data, copySize);
		if ( copySize < entry->byteSize )
			std::memset(entry->constants.data() + copySize, 0, entry->byteSize - copySize);

		return;
	}

	@autoreleasepool
	{
		// Draws that are already recorded keep the old contents
		if ( entry->buffer == nil || impl->isInUseByDraw(*entry) )
		{
			id<MTLBuffer> replacement = [impl->device newBufferWithLength:entry->byteSize options:MTLResourceStorageModeShared];
			if ( replacement == nil )
			{
				logFailure("unable to replace a buffer");
				return;
			}

			entry->buffer = replacement;
			entry->lastDrawSerial = 0;
		}

		uint8_t* contents = static_cast<uint8_t*>(entry->buffer.contents);
		std::memcpy(contents, data, copySize);
		if ( copySize < entry->byteSize )
			std::memset(contents + copySize, 0, entry->byteSize - copySize);
	}
}

bool MetalDevice::updateDynamicBuffer(GpuBufferHandle buf, const void* data, size_t byteSize)
{
	Impl::BufferEntry* entry = impl->findBuffer(buf);
	if ( entry == nullptr || data == nullptr )
		return false;

	if ( entry->access != GpuBufferAccess::DynamicWrite || byteSize > entry->byteSize )
		return false;

	if ( entry->usage == GpuBufferUsage::Constant )
	{
		std::memcpy(entry->constants.data(), data, byteSize);
		return true;
	}

	@autoreleasepool
	{
		// "Discard": draws that are already recorded keep the old buffer, which
		// stays alive for as long as their command buffer refers to it
		if ( entry->buffer == nil || impl->isInUseByDraw(*entry) )
		{
			id<MTLBuffer> replacement = [impl->device newBufferWithLength:entry->byteSize options:MTLResourceStorageModeShared];
			if ( replacement == nil )
			{
				logFailure("unable to replace a dynamic buffer");
				return false;
			}

			entry->buffer = replacement;
			entry->lastDrawSerial = 0;
		}

		std::memcpy(entry->buffer.contents, data, byteSize);
	}

	return true;
}

void MetalDevice::destroyBuffer(GpuBufferHandle buf)
{
	// A command buffer keeps the buffers of its recorded draws alive by itself
	impl->buffers.erase(buf.id);
}

//////////////////////////////////////////////////////////////////////////
// Textures and samplers
//////////////////////////////////////////////////////////////////////////

GpuTextureHandle MetalDevice::createTexture2D(uint32_t width, uint32_t height, GpuTextureFormat format, const void* initData, uint32_t rowPitch)
{
	if ( impl->device == nil || width == 0 || height == 0 )
		return GpuTextureHandle();

	@autoreleasepool
	{
		const MTLPixelFormat pixelFormat = toMetalFormat(impl->device, format);
		if ( pixelFormat == MTLPixelFormatInvalid )
			return GpuTextureHandle();

		MTLTextureDescriptor* desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:pixelFormat width:width height:height mipmapped:NO];
		desc.usage = MTLTextureUsageShaderRead;

		// Depth formats cannot be CPU-visible (nor filled from memory)
		desc.storageMode = isDepthFormat(format) ? MTLStorageModePrivate : cpuVisibleTextureStorage(impl->device);

		id<MTLTexture> texture = [impl->device newTextureWithDescriptor:desc];
		if ( texture == nil )
		{
			logFailure("unable to create a 2D texture");
			return GpuTextureHandle();
		}

		if ( initData != nullptr && !isDepthFormat(format) )
		{
			[texture replaceRegion:MTLRegionMake2D(0, 0, width, height) mipmapLevel:0 withBytes:initData bytesPerRow:rowPitch];
		}

		GpuTextureHandle handle;
		handle.id = impl->newId();
		impl->textures.emplace(handle.id, texture);

		return handle;
	}
}

GpuTextureHandle MetalDevice::createTexture3D(uint32_t width, uint32_t height, uint32_t depth, GpuTextureFormat format, const void* initData, uint32_t rowPitch, uint32_t slicePitch)
{
	if ( impl->device == nil || width == 0 || height == 0 || depth == 0 )
		return GpuTextureHandle();

	@autoreleasepool
	{
		const MTLPixelFormat pixelFormat = toMetalFormat(impl->device, format);
		if ( pixelFormat == MTLPixelFormatInvalid || isDepthFormat(format) )
			return GpuTextureHandle();

		MTLTextureDescriptor* desc = [[MTLTextureDescriptor alloc] init];
		desc.textureType = MTLTextureType3D;
		desc.pixelFormat = pixelFormat;
		desc.width = width;
		desc.height = height;
		desc.depth = depth;
		desc.mipmapLevelCount = 1;
		desc.usage = MTLTextureUsageShaderRead;
		desc.storageMode = cpuVisibleTextureStorage(impl->device);

		id<MTLTexture> texture = [impl->device newTextureWithDescriptor:desc];
		if ( texture == nil )
		{
			logFailure("unable to create a 3D texture");
			return GpuTextureHandle();
		}

		if ( initData != nullptr )
		{
			[texture replaceRegion:MTLRegionMake3D(0, 0, 0, width, height, depth) mipmapLevel:0 slice:0
				withBytes:initData bytesPerRow:rowPitch bytesPerImage:slicePitch];
		}

		GpuTextureHandle handle;
		handle.id = impl->newId();
		impl->textures.emplace(handle.id, texture);

		return handle;
	}
}

void MetalDevice::destroyTexture(GpuTextureHandle tex)
{
	impl->textures.erase(tex.id);
}

GpuSamplerHandle MetalDevice::createSampler(GpuFilterMode filter)
{
	if ( impl->device == nil )
		return GpuSamplerHandle();

	@autoreleasepool
	{
		const MTLSamplerMinMagFilter minMagFilter = (filter == GpuFilterMode::Linear) ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;

		MTLSamplerDescriptor* desc = [[MTLSamplerDescriptor alloc] init];
		desc.minFilter = minMagFilter;
		desc.magFilter = minMagFilter;
		desc.mipFilter = MTLSamplerMipFilterNotMipmapped;		// textures have a single level

		// Outside of the texture everything is transparent black
		desc.sAddressMode = MTLSamplerAddressModeClampToBorderColor;
		desc.tAddressMode = MTLSamplerAddressModeClampToBorderColor;
		desc.rAddressMode = MTLSamplerAddressModeClampToBorderColor;
		desc.borderColor = MTLSamplerBorderColorTransparentBlack;

		id<MTLSamplerState> sampler = [impl->device newSamplerStateWithDescriptor:desc];
		if ( sampler == nil )
		{
			logFailure("unable to create a sampler");
			return GpuSamplerHandle();
		}

		GpuSamplerHandle handle;
		handle.id = impl->newId();
		impl->samplers.emplace(handle.id, sampler);

		return handle;
	}
}

void MetalDevice::destroySampler(GpuSamplerHandle smp)
{
	impl->samplers.erase(smp.id);
}

//////////////////////////////////////////////////////////////////////////
// Shaders and pipeline states
//////////////////////////////////////////////////////////////////////////

GpuVertexShaderHandle MetalDevice::compileVertexShader(const std::string& source, const std::string& entryPoint, const std::vector<GpuVertexAttribute>& layout, std::string& errorOut)
{
	@autoreleasepool
	{
		Impl::VertexShaderEntry entry;
		entry.function = impl->compileFunction(source, entryPoint, MTLFunctionTypeVertex, errorOut);
		if ( entry.function == nil )
			return GpuVertexShaderHandle();

		// One interleaved stream of float vectors. Its stride is the extent of
		// the attributes, which is exactly how VertexLayout packs a vertex.
		MTLVertexDescriptor* descriptor = [MTLVertexDescriptor vertexDescriptor];

		NSUInteger stride = 0;
		for ( const GpuVertexAttribute& attr : layout )
		{
			const int attributeIndex = attributeIndexForSemantic(attr.semantic, attr.semanticIndex);
			const MTLVertexFormat vertexFormat = toFloatVectorFormat(attr.floatCount);
			if ( attributeIndex < 0 || vertexFormat == MTLVertexFormatInvalid )
			{
				errorOut = "Unsupported vertex attribute '" + std::string((attr.semantic != nullptr) ? attr.semantic : "<null>")
					+ std::to_string(attr.semanticIndex) + "' for entry point '" + entryPoint + "'";
				return GpuVertexShaderHandle();
			}

			descriptor.attributes[attributeIndex].format = vertexFormat;
			descriptor.attributes[attributeIndex].offset = attr.byteOffset;
			descriptor.attributes[attributeIndex].bufferIndex = vertexStreamSlot;

			stride = std::max<NSUInteger>(stride, attr.byteOffset + sizeof(float) * attr.floatCount);
		}

		if ( stride > 0 )
		{
			descriptor.layouts[vertexStreamSlot].stride = stride;
			descriptor.layouts[vertexStreamSlot].stepFunction = MTLVertexStepFunctionPerVertex;
			descriptor.layouts[vertexStreamSlot].stepRate = 1;
		}

		entry.vertexDescriptor = descriptor;

		GpuVertexShaderHandle handle;
		handle.id = impl->newId();
		impl->vertexShaders.emplace(handle.id, entry);

		return handle;
	}
}

void MetalDevice::destroyVertexShader(GpuVertexShaderHandle vs)
{
	auto it = impl->vertexShaders.find(vs.id);
	if ( it == impl->vertexShaders.end() )
		return;

	impl->dropPipelinesUsing(vs.id, true);
	impl->vertexShaders.erase(it);
}

GpuPixelShaderHandle MetalDevice::compilePixelShader(const std::string& source, const std::string& entryPoint, std::string& errorOut)
{
	@autoreleasepool
	{
		id<MTLFunction> function = impl->compileFunction(source, entryPoint, MTLFunctionTypeFragment, errorOut);
		if ( function == nil )
			return GpuPixelShaderHandle();

		GpuPixelShaderHandle handle;
		handle.id = impl->newId();
		impl->pixelShaders.emplace(handle.id, function);

		return handle;
	}
}

void MetalDevice::destroyPixelShader(GpuPixelShaderHandle ps)
{
	auto it = impl->pixelShaders.find(ps.id);
	if ( it == impl->pixelShaders.end() )
		return;

	impl->dropPipelinesUsing(ps.id, false);
	impl->pixelShaders.erase(it);
}

GpuRasterStateHandle MetalDevice::getRasterizerState(bool wireframe, GpuCullMode cullMode)
{
	if ( impl->device == nil )
		return GpuRasterStateHandle();

	const uint32_t rasterFlags = ((wireframe ? 1u : 0u) << 2) | static_cast<uint32_t>(cullMode);

	GpuRasterStateHandle handle;

	auto cached = impl->rasterStateCache.find(rasterFlags);
	if ( cached != impl->rasterStateCache.end() )
	{
		handle.id = cached->second;
		return handle;
	}

	// Fill and cull modes are set on the encoder at draw time; there is no
	// Metal object behind a rasterizer state
	Impl::RasterState state;
	state.wireframe = wireframe;
	state.cullMode = cullMode;

	handle.id = impl->newId();
	impl->rasterStates.emplace(handle.id, state);
	impl->rasterStateCache.emplace(rasterFlags, handle.id);

	return handle;
}

GpuDepthStateHandle MetalDevice::getDepthStencilState(bool depthTest)
{
	if ( impl->device == nil )
		return GpuDepthStateHandle();

	const uint32_t dsFlags = depthTest ? 1u : 0u;

	GpuDepthStateHandle handle;

	auto cached = impl->depthStencilStateCache.find(dsFlags);
	if ( cached != impl->depthStencilStateCache.end() )
	{
		handle.id = cached->second;
		return handle;
	}

	@autoreleasepool
	{
		// Depth is always written; without the depth test every fragment passes
		MTLDepthStencilDescriptor* desc = [[MTLDepthStencilDescriptor alloc] init];
		desc.depthCompareFunction = depthTest ? MTLCompareFunctionLessEqual : MTLCompareFunctionAlways;
		desc.depthWriteEnabled = YES;

		id<MTLDepthStencilState> depthStencilState = [impl->device newDepthStencilStateWithDescriptor:desc];
		if ( depthStencilState == nil )
		{
			logFailure("unable to create a depth-stencil state");
			return GpuDepthStateHandle();
		}

		handle.id = impl->newId();
		impl->depthStencilStates.emplace(handle.id, depthStencilState);
		impl->depthStencilStateCache.emplace(dsFlags, handle.id);
	}

	return handle;
}

//////////////////////////////////////////////////////////////////////////
// Commands / draw
//////////////////////////////////////////////////////////////////////////

void MetalDevice::setViewport(const GpuViewport& vp)
{
	impl->viewport.originX = vp.x;
	impl->viewport.originY = vp.y;
	impl->viewport.width = vp.width;
	impl->viewport.height = vp.height;
	impl->viewport.znear = vp.minDepth;
	impl->viewport.zfar = vp.maxDepth;

	impl->viewportSet = (vp.width > 0.0f && vp.height > 0.0f);
}

void MetalDevice::setRenderTargets(GpuRenderTargetHandle rt, GpuDepthTargetHandle dt)
{
	if ( impl->device == nil )
		return;

	if ( rt == impl->boundRenderTarget && dt == impl->boundDepthTarget )
		return;

	@autoreleasepool
	{
		// The pass on the outgoing targets is over (including their pending clears)
		impl->finishPass();
	}

	impl->boundRenderTarget = (impl->findRenderTarget(rt) != nullptr) ? rt : GpuRenderTargetHandle();
	impl->boundDepthTarget = (impl->findDepthTarget(dt) != nullptr) ? dt : GpuDepthTargetHandle();
}

void MetalDevice::clearRenderTarget(GpuRenderTargetHandle rt, float r, float g, float b, float a)
{
	Impl::RenderTargetEntry* entry = impl->findRenderTarget(rt);
	if ( entry == nullptr )
		return;

	// A clear starts a new pass on the target; whatever follows loads from it
	if ( impl->boundRenderTarget == rt )
		impl->endPass();

	entry->clearPending = true;
	entry->clearColor = MTLClearColorMake(r, g, b, a);
}

void MetalDevice::clearDepthTarget(GpuDepthTargetHandle dt, float depth)
{
	Impl::DepthTargetEntry* entry = impl->findDepthTarget(dt);
	if ( entry == nullptr )
		return;

	if ( impl->boundDepthTarget == dt )
		impl->endPass();

	entry->clearPending = true;
	entry->clearDepth = depth;
}

void MetalDevice::setVertexShader(GpuVertexShaderHandle vs, GpuBufferHandle vsConstBuffer)
{
	// Triangle lists are the only topology; it is named by the draw call
	impl->boundVertexShader = vs;
	impl->boundVertexConsts = vsConstBuffer;
}

void MetalDevice::setPixelShader(GpuPixelShaderHandle ps)
{
	impl->boundPixelShader = ps;
}

void MetalDevice::setPixelConstantBuffer(GpuBufferHandle psConstBuffer)
{
	impl->boundPixelConsts = psConstBuffer;
}

void MetalDevice::setPixelTexturesAndSamplers(uint32_t startSlot, const GpuTextureHandle* textureHandles, const GpuSamplerHandle* samplerHandles, uint32_t count)
{
	if ( count == 0 || startSlot >= maxTextureSlots )
		return;

	if ( count > maxTextureSlots - startSlot )
		count = maxTextureSlots - startSlot;

	// Empty handles (and missing arrays) unbind their slots
	for ( uint32_t i = 0; i < count; ++i )
	{
		impl->boundTextures[startSlot + i] = (textureHandles != nullptr) ? textureHandles[i] : GpuTextureHandle();
		impl->boundSamplers[startSlot + i] = (samplerHandles != nullptr) ? samplerHandles[i] : GpuSamplerHandle();
	}
}

void MetalDevice::setRasterizerState(GpuRasterStateHandle state)
{
	impl->boundRasterState = state;
}

void MetalDevice::setDepthStencilState(GpuDepthStateHandle state)
{
	impl->boundDepthState = state;
}

void MetalDevice::setGeometry(GpuBufferHandle vb, uint32_t /*stride*/, GpuBufferHandle ib)
{
	// The stride is part of the vertex shader's vertex descriptor (see compileVertexShader)
	impl->boundVertexBuffer = vb;
	impl->boundIndexBuffer = ib;
}

void MetalDevice::drawIndexed(uint32_t indexCount)
{
	if ( impl->device == nil || indexCount == 0 )
		return;

	@autoreleasepool
	{
		Impl::BufferEntry* vertexBuffer = impl->findBuffer(impl->boundVertexBuffer);
		Impl::BufferEntry* indexBuffer = impl->findBuffer(impl->boundIndexBuffer);
		if ( vertexBuffer == nullptr || vertexBuffer->buffer == nil || indexBuffer == nullptr || indexBuffer->buffer == nil )
			return;

		// Never read indices past the end of the index buffer
		if ( static_cast<size_t>(indexCount) * sizeof(uint32_t) > indexBuffer->byteSize )
			return;

		if ( !impl->beginPass() )
			return;

		id<MTLRenderPipelineState> pipeline = impl->pipelineForPass();
		if ( pipeline == nil )
			return;

		id<MTLRenderCommandEncoder> encoder = impl->encoder;

		// A pass does not inherit anything from the one before it, and draws are
		// few, so the complete state is simply set for every draw.
		[encoder setRenderPipelineState:pipeline];

		if ( impl->viewportSet )
			[encoder setViewport:impl->viewport];

		// Rasterizer state: counter-clockwise triangles face front, as in Dx11Device
		bool wireframe = false;
		GpuCullMode cullMode = GpuCullMode::None;

		auto rasterIt = impl->rasterStates.find(impl->boundRasterState.id);
		if ( rasterIt != impl->rasterStates.end() )
		{
			wireframe = rasterIt->second.wireframe;
			cullMode = rasterIt->second.cullMode;
		}

		MTLCullMode metalCullMode = MTLCullModeNone;
		switch ( cullMode )
		{
		case GpuCullMode::None:		metalCullMode = MTLCullModeNone;	break;
		case GpuCullMode::Front:	metalCullMode = MTLCullModeFront;	break;
		case GpuCullMode::Back:		metalCullMode = MTLCullModeBack;	break;
		}

		[encoder setFrontFacingWinding:MTLWindingCounterClockwise];
		[encoder setCullMode:metalCullMode];
		[encoder setTriangleFillMode:wireframe ? MTLTriangleFillModeLines : MTLTriangleFillModeFill];

		// Depth state only means something when the pass has a depth attachment
		if ( impl->passDepthFormat != MTLPixelFormatInvalid )
		{
			id<MTLDepthStencilState> depthStencilState = impl->defaultDepthStencilState;

			auto depthIt = impl->depthStencilStates.find(impl->boundDepthState.id);
			if ( depthIt != impl->depthStencilStates.end() )
				depthStencilState = depthIt->second;

			[encoder setDepthStencilState:depthStencilState];
		}

		// Constants are copied now, so the renderer is free to rewrite them for the next draw
		impl->bindConstants(impl->boundVertexConsts, true);
		impl->bindConstants(impl->boundPixelConsts, false);

		[encoder setVertexBuffer:vertexBuffer->buffer offset:0 atIndex:vertexStreamSlot];

		for ( uint32_t slot = 0; slot < maxTextureSlots; ++slot )
		{
			auto texIt = impl->textures.find(impl->boundTextures[slot].id);
			if ( texIt != impl->textures.end() )
				[encoder setFragmentTexture:texIt->second atIndex:slot];

			auto smpIt = impl->samplers.find(impl->boundSamplers[slot].id);
			if ( smpIt != impl->samplers.end() )
				[encoder setFragmentSamplerState:smpIt->second atIndex:slot];
		}

		[encoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:indexCount indexType:MTLIndexTypeUInt32
			indexBuffer:indexBuffer->buffer indexBufferOffset:0];

		// These contents now belong to a recorded draw (see updateDynamicBuffer)
		vertexBuffer->lastDrawSerial = impl->recordingSerial;
		indexBuffer->lastDrawSerial = impl->recordingSerial;
	}
}

std::unique_ptr<IGpuDevice> createDefaultGpuDevice()
{
	return std::make_unique<MetalDevice>();
}

#endif // __APPLE__
