////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

// Vulkan implementation of IGpuDevice.
//
// How the immediate-style IGpuDevice commands map onto Vulkan:
//
//  - Commands are recorded into one VkCommandBuffer at a time. A render pass is
//    opened lazily by the first draw after the targets were bound, and closed
//    before anything that cannot happen inside a pass: switching targets,
//    clearing a bound target, reading back, presenting, flushing.
//  - A clear is remembered on its target and becomes the load operation of the
//    next pass that renders to it, so a depth clear in the middle of a frame
//    simply splits the frame into two passes.
//  - Draws are deferred until the command buffer is submitted, while the
//    renderer rewrites its constant buffers before every draw. Constant buffers
//    are therefore kept as plain bytes and copied into a uniform arena at each
//    draw (bound through dynamic uniform buffer offsets), and a vertex buffer
//    that a recorded draw still refers to is replaced (not overwritten) on its
//    next update.
//  - Every submission is waited for (presentSwapChain(), readbackRenderTarget()
//    and flush() submit). Nothing is ever in flight between two submissions,
//    which keeps resource lifetimes simple: whatever is destroyed while
//    commands are recorded is released right after the next submission, and the
//    uniform arena and the descriptor pool are recycled at the same time.
//  - There is one descriptor set layout for every shader: two dynamic uniform
//    buffers (bindings 0 and 1) and an array of combined image samplers
//    (binding 2). A set is written when the bound textures change and reused
//    for as long as they stay the same.
//
// Clip space matches Direct3D in depth ([0, 1], see D3d/EigenHelpers.h) but not
// in y, which points down in Vulkan. The viewport is given a negative height
// (core since Vulkan 1.1) to turn it back up, so the renderer's transforms and
// the triangle winding are used unchanged and images come out the same way up
// as on the other backends.
//
// Optional device features (wireframe fill, dynamically indexed sampler arrays)
// are only used where the driver has them, and clipping is done by the shaders
// themselves, so nothing here depends on more than a software rasterizer
// offers.
//
// Setting the environment variable DIRECT5D_VULKAN_VALIDATION to a non-empty
// value enables the Khronos validation layer when it is installed.

#include "Rhi/VulkanDevice.h"

#include <vulkan/vulkan.h>

#include <shaderc/shaderc.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <map>
#include <set>
#include <tuple>
#include <unordered_map>

namespace
{
	// Texture / sampler slots tracked for the fragment stage. The number that
	// is actually bound is limited by the device (Impl::textureSlots).
	const uint32_t maxTextureSlots = 32;

	// Size of the arena that the constants of recorded draws are copied into.
	// When it is full the recorded commands are submitted and it starts over.
	const VkDeviceSize uniformArenaSize = 4u * 1024u * 1024u;

	// Largest constant block a shader can see (further limited by the device)
	const VkDeviceSize maxUniformRange = 65536;

	// Descriptor sets that can be written between two submissions
	const uint32_t maxDescriptorSets = 256;

	// Resource creation reports failure through an empty handle; the reason is
	// only available here, so leave it on stderr for diagnosis.
	void logFailure(const std::string& what)
	{
		std::fprintf(stderr, "VulkanDevice: %s\n", what.c_str());
	}

	void logFailure(const std::string& what, VkResult result)
	{
		std::fprintf(stderr, "VulkanDevice: %s (VkResult %d)\n", what.c_str(), static_cast<int>(result));
	}

	VkFormat toVulkanFormat(GpuTextureFormat format)
	{
		switch ( format )
		{
		case GpuTextureFormat::R8Unorm:			return VK_FORMAT_R8_UNORM;
		case GpuTextureFormat::R16Unorm:		return VK_FORMAT_R16_UNORM;
		case GpuTextureFormat::R32Float:		return VK_FORMAT_R32_SFLOAT;
		case GpuTextureFormat::RGBA8Unorm:		return VK_FORMAT_R8G8B8A8_UNORM;
		case GpuTextureFormat::BGRA8Unorm:		return VK_FORMAT_B8G8R8A8_UNORM;
		case GpuTextureFormat::D24UnormS8Uint:	return VK_FORMAT_D24_UNORM_S8_UINT;
		}

		return VK_FORMAT_UNDEFINED;
	}

	bool isDepthFormat(GpuTextureFormat format)
	{
		return format == GpuTextureFormat::D24UnormS8Uint;
	}

	VkFormat toFloatVectorFormat(uint32_t floatCount)
	{
		switch ( floatCount )
		{
		case 1:	return VK_FORMAT_R32_SFLOAT;
		case 2:	return VK_FORMAT_R32G32_SFLOAT;
		case 3:	return VK_FORMAT_R32G32B32_SFLOAT;
		case 4:	return VK_FORMAT_R32G32B32A32_SFLOAT;
		}

		return VK_FORMAT_UNDEFINED;
	}

	// The layout(location = n) that the .glsl shaders use for a semantic, or
	// -1 for a semantic they do not know.
	int attributeLocationForSemantic(const char* semantic, uint32_t semanticIndex)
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

	// The access and pipeline stages that go with an image layout, for the
	// layouts that this device moves images between
	void describeLayout(VkImageLayout layout, VkAccessFlags& access, VkPipelineStageFlags& stage)
	{
		switch ( layout )
		{
		case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
			access = VK_ACCESS_TRANSFER_WRITE_BIT;
			stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
			break;
		case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
			access = VK_ACCESS_TRANSFER_READ_BIT;
			stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
			break;
		case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
			access = VK_ACCESS_SHADER_READ_BIT;
			stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
			break;
		case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
			access = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
			stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
			break;
		case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
			access = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
			stage = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
			break;
		case VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL:
			access = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
			stage = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
			break;
		default:
			// VK_IMAGE_LAYOUT_UNDEFINED: nothing to wait for
			access = 0;
			stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
			break;
		}
	}

	void transitionImage(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect, VkImageLayout oldLayout, VkImageLayout newLayout)
	{
		VkAccessFlags srcAccess = 0;
		VkAccessFlags dstAccess = 0;
		VkPipelineStageFlags srcStage = 0;
		VkPipelineStageFlags dstStage = 0;
		describeLayout(oldLayout, srcAccess, srcStage);
		describeLayout(newLayout, dstAccess, dstStage);

		VkImageMemoryBarrier barrier{};
		barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		barrier.srcAccessMask = srcAccess;
		barrier.dstAccessMask = dstAccess;
		barrier.oldLayout = oldLayout;
		barrier.newLayout = newLayout;
		barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.image = image;
		barrier.subresourceRange.aspectMask = aspect;
		barrier.subresourceRange.baseMipLevel = 0;
		barrier.subresourceRange.levelCount = 1;
		barrier.subresourceRange.baseArrayLayer = 0;
		barrier.subresourceRange.layerCount = 1;

		vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
	}

	VkDeviceSize alignUp(VkDeviceSize value, VkDeviceSize alignment)
	{
		return (alignment > 1) ? ((value + alignment - 1) / alignment) * alignment : value;
	}

	// Discrete GPUs first, software rasterizers last
	int deviceTypeRank(VkPhysicalDeviceType type)
	{
		switch ( type )
		{
		case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:		return 4;
		case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:	return 3;
		case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:		return 2;
		case VK_PHYSICAL_DEVICE_TYPE_CPU:				return 1;
		default:										return 0;
		}
	}

	bool envFlagSet(const char* name)
	{
		const char* value = std::getenv(name);
		return value != nullptr && value[0] != '\0' && std::strcmp(value, "0") != 0;
	}
}

//////////////////////////////////////////////////////////////////////////
// Device state
//////////////////////////////////////////////////////////////////////////

struct VulkanDevice::Impl
{
	// A buffer in host-visible, coherent memory that stays mapped
	struct HostBuffer
	{
		VkBuffer buffer = VK_NULL_HANDLE;
		VkDeviceMemory memory = VK_NULL_HANDLE;
		void* mapped = nullptr;
		VkDeviceSize size = 0;
	};

	struct ImageResource
	{
		VkImage image = VK_NULL_HANDLE;
		VkDeviceMemory memory = VK_NULL_HANDLE;
		VkImageView view = VK_NULL_HANDLE;
	};

	struct BufferEntry
	{
		GpuBufferUsage usage = GpuBufferUsage::Vertex;
		GpuBufferAccess access = GpuBufferAccess::Default;
		size_t byteSize = 0;

		// Vertex and index buffers
		HostBuffer buffer;
		// Epoch of the last recorded draw that reads this buffer
		uint64_t lastDrawEpoch = 0;

		// Constant buffers: plain bytes, copied into the uniform arena per draw.
		// The copy is reused while neither the bytes nor the arena have changed.
		std::vector<uint8_t> constants;
		uint64_t constantsVersion = 1;
		uint64_t arenaVersion = 0;
		uint64_t arenaEpoch = 0;
		uint32_t arenaOffset = 0;
	};

	struct TextureEntry
	{
		ImageResource image;
		bool is3D = false;
		// The layout the image is sampled in
		VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	};

	struct RenderTargetEntry
	{
		ImageResource image;

		uint32_t width = 0;
		uint32_t height = 0;
		GpuTextureFormat format = GpuTextureFormat::RGBA8Unorm;
		VkFormat vkFormat = VK_FORMAT_UNDEFINED;

		// Readback targets are copied into this staging buffer to be read
		bool readback = false;
		HostBuffer staging;

		// Back-buffer targets live and die with their swap chain
		bool ownedBySwapChain = false;

		// A requested clear, carried out by the next pass that renders here
		bool clearPending = false;
		VkClearColorValue clearColor{};
	};

	struct DepthTargetEntry
	{
		ImageResource image;

		uint32_t width = 0;
		uint32_t height = 0;

		bool clearPending = false;
		float clearDepth = 1.0f;
	};

	struct SwapChainEntry
	{
		GpuRenderTargetHandle renderTarget;
	};

	struct VertexShaderEntry
	{
		VkShaderModule module = VK_NULL_HANDLE;
		std::vector<VkVertexInputAttributeDescription> attributes;
		uint32_t stride = 0;
	};

	struct PixelShaderEntry
	{
		VkShaderModule module = VK_NULL_HANDLE;
		// Whether the shader samples volume (3D) textures: decides what an
		// unbound texture slot is filled with
		bool samples3D = false;
	};

	struct RasterState
	{
		bool wireframe = false;
		GpuCullMode cullMode = GpuCullMode::None;
	};

	// (color format, depth format, clear color on load, clear depth on load)
	using RenderPassKey = std::tuple<VkFormat, VkFormat, bool, bool>;

	// (render target, depth target or 0)
	using FramebufferKey = std::pair<uint32_t, uint32_t>;

	// (vertex shader, pixel shader, color format, depth format, wireframe,
	// cull mode, depth test, vertex stride)
	using PipelineKey = std::tuple<uint32_t, uint32_t, VkFormat, VkFormat, bool, int, bool, uint32_t>;

	uint32_t newId() { return nextId++; }

	// Ids are unique across every resource type and never reused
	uint32_t nextId = 1;

	// Core objects ////////////////////////////////////////////////////////////

	VkInstance instance = VK_NULL_HANDLE;
	VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
	VkDevice device = VK_NULL_HANDLE;
	uint32_t queueFamily = 0;
	VkQueue queue = VK_NULL_HANDLE;

	VkPhysicalDeviceMemoryProperties memoryProperties{};
	VkPhysicalDeviceLimits limits{};
	VkPhysicalDeviceFeatures enabledFeatures{};

	VkCommandPool commandPool = VK_NULL_HANDLE;
	// The frame's commands, and a second buffer for work that has to happen
	// right away (uploads, initial image layouts)
	VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
	VkCommandBuffer immediateBuffer = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;

	VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
	VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
	VkDescriptorPool descriptorPool = VK_NULL_HANDLE;

	// Number of elements in the combined image sampler array (binding 2)
	uint32_t textureSlots = 0;

	VkFormat depthTargetFormat = VK_FORMAT_UNDEFINED;

	// Constants of the recorded draws. The first uniformRange bytes stay zero
	// and stand in for a constant buffer that is not bound.
	HostBuffer uniformArena;
	VkDeviceSize uniformRange = 0;
	VkDeviceSize uniformAlignment = 1;
	VkDeviceSize arenaOffset = 0;

	// What an unbound texture slot is filled with
	ImageResource dummyTexture2D;
	ImageResource dummyTexture3D;
	VkSampler dummySampler = VK_NULL_HANDLE;

	std::unique_ptr<shaderc::Compiler> shaderCompiler;

	// Resources ///////////////////////////////////////////////////////////////

	std::unordered_map<uint32_t, BufferEntry> buffers;
	std::unordered_map<uint32_t, TextureEntry> textures;
	std::unordered_map<uint32_t, VkSampler> samplers;
	std::unordered_map<uint32_t, RenderTargetEntry> renderTargets;
	std::unordered_map<uint32_t, DepthTargetEntry> depthTargets;
	std::unordered_map<uint32_t, SwapChainEntry> swapChains;
	std::unordered_map<uint32_t, VertexShaderEntry> vertexShaders;
	std::unordered_map<uint32_t, PixelShaderEntry> pixelShaders;

	// Pipeline states by handle id, and the cache from their creation flags to
	// that id. There is no Vulkan object behind either: both are baked into
	// the pipelines.
	std::unordered_map<uint32_t, RasterState> rasterStates;
	std::unordered_map<uint32_t, bool> depthStencilStates;
	std::unordered_map<uint32_t, uint32_t> rasterStateCache;
	std::unordered_map<uint32_t, uint32_t> depthStencilStateCache;

	// Built on first use and owned by the device
	std::map<RenderPassKey, VkRenderPass> renderPasses;
	std::map<FramebufferKey, VkFramebuffer> framebuffers;
	std::map<PipelineKey, VkPipeline> pipelines;
	std::set<PipelineKey> failedPipelines;

	// Recording state /////////////////////////////////////////////////////////

	// Advanced by every submission: what belongs to an older epoch is no
	// longer referred to by any command
	uint64_t epoch = 1;

	// Whether commandBuffer holds commands that were not submitted yet
	bool recording = false;

	// Whether a render pass is open, and what it renders to
	bool inPass = false;
	VkFormat passColorFormat = VK_FORMAT_UNDEFINED;
	VkFormat passDepthFormat = VK_FORMAT_UNDEFINED;
	VkExtent2D passExtent{0, 0};

	// Destruction of objects that recorded commands may still refer to
	std::vector<std::function<void()>> garbage;

	// The descriptor set of the last draw, and the textures it was written for
	VkDescriptorSet cachedSet = VK_NULL_HANDLE;
	VkImageView cachedSetViews[maxTextureSlots] = {};
	VkSampler cachedSetSamplers[maxTextureSlots] = {};
	VkImageLayout cachedSetLayouts[maxTextureSlots] = {};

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
	uint32_t boundVertexStride = 0;

	bool viewportSet = false;
	GpuViewport viewport = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};

	~Impl() { destroyAll(); }

	// Lookups /////////////////////////////////////////////////////////////////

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

	// True while a recorded draw reads the buffer's contents
	bool isInUseByDraw(const BufferEntry& entry) const
	{
		return recording && entry.lastDrawEpoch == epoch;
	}

	// Memory, buffers and images //////////////////////////////////////////////

	bool findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags properties, uint32_t& typeIndexOut) const
	{
		for ( uint32_t i = 0; i < memoryProperties.memoryTypeCount; ++i )
		{
			if ( (typeBits & (1u << i)) != 0 && (memoryProperties.memoryTypes[i].propertyFlags & properties) == properties )
			{
				typeIndexOut = i;
				return true;
			}
		}

		return false;
	}

	void destroyHostBuffer(HostBuffer& buffer)
	{
		if ( device == VK_NULL_HANDLE )
			return;

		// Freeing the memory unmaps it
		if ( buffer.buffer != VK_NULL_HANDLE )
			vkDestroyBuffer(device, buffer.buffer, nullptr);

		if ( buffer.memory != VK_NULL_HANDLE )
			vkFreeMemory(device, buffer.memory, nullptr);

		buffer = HostBuffer();
	}

	bool createHostBuffer(VkDeviceSize size, VkBufferUsageFlags usage, HostBuffer& out)
	{
		out = HostBuffer();

		VkBufferCreateInfo bufferInfo{};
		bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bufferInfo.size = std::max<VkDeviceSize>(size, 1);
		bufferInfo.usage = usage;
		bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

		VkResult result = vkCreateBuffer(device, &bufferInfo, nullptr, &out.buffer);
		if ( result != VK_SUCCESS )
		{
			out = HostBuffer();
			logFailure("vkCreateBuffer failed", result);
			return false;
		}

		VkMemoryRequirements requirements{};
		vkGetBufferMemoryRequirements(device, out.buffer, &requirements);

		VkMemoryAllocateInfo allocInfo{};
		allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		allocInfo.allocationSize = requirements.size;

		if ( !findMemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, allocInfo.memoryTypeIndex) )
		{
			logFailure("no host-visible memory type for a buffer");
			destroyHostBuffer(out);
			return false;
		}

		result = vkAllocateMemory(device, &allocInfo, nullptr, &out.memory);
		if ( result != VK_SUCCESS )
		{
			out.memory = VK_NULL_HANDLE;
			logFailure("vkAllocateMemory failed for a buffer", result);
			destroyHostBuffer(out);
			return false;
		}

		result = vkBindBufferMemory(device, out.buffer, out.memory, 0);
		if ( result == VK_SUCCESS )
			result = vkMapMemory(device, out.memory, 0, VK_WHOLE_SIZE, 0, &out.mapped);

		if ( result != VK_SUCCESS || out.mapped == nullptr )
		{
			logFailure("unable to bind or map buffer memory", result);
			destroyHostBuffer(out);
			return false;
		}

		out.size = bufferInfo.size;

		return true;
	}

	void destroyImage(ImageResource& image)
	{
		if ( device == VK_NULL_HANDLE )
			return;

		if ( image.view != VK_NULL_HANDLE )
			vkDestroyImageView(device, image.view, nullptr);

		if ( image.image != VK_NULL_HANDLE )
			vkDestroyImage(device, image.image, nullptr);

		if ( image.memory != VK_NULL_HANDLE )
			vkFreeMemory(device, image.memory, nullptr);

		image = ImageResource();
	}

	// One mip level, one layer. viewAspect is what the image view exposes.
	bool createImage(VkImageType type, VkFormat format, uint32_t width, uint32_t height, uint32_t depth, VkImageUsageFlags usage,
		VkImageAspectFlags viewAspect, ImageResource& out)
	{
		out = ImageResource();

		VkImageCreateInfo imageInfo{};
		imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		imageInfo.imageType = type;
		imageInfo.format = format;
		imageInfo.extent.width = std::max<uint32_t>(width, 1);
		imageInfo.extent.height = std::max<uint32_t>(height, 1);
		imageInfo.extent.depth = std::max<uint32_t>(depth, 1);
		imageInfo.mipLevels = 1;
		imageInfo.arrayLayers = 1;
		imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
		imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
		imageInfo.usage = usage;
		imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

		VkResult result = vkCreateImage(device, &imageInfo, nullptr, &out.image);
		if ( result != VK_SUCCESS )
		{
			out = ImageResource();
			logFailure("vkCreateImage failed", result);
			return false;
		}

		VkMemoryRequirements requirements{};
		vkGetImageMemoryRequirements(device, out.image, &requirements);

		VkMemoryAllocateInfo allocInfo{};
		allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		allocInfo.allocationSize = requirements.size;

		// Device-local where there is such a thing; anything that fits otherwise
		if ( !findMemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, allocInfo.memoryTypeIndex)
			&& !findMemoryType(requirements.memoryTypeBits, 0, allocInfo.memoryTypeIndex) )
		{
			logFailure("no memory type for an image");
			destroyImage(out);
			return false;
		}

		result = vkAllocateMemory(device, &allocInfo, nullptr, &out.memory);
		if ( result != VK_SUCCESS )
		{
			out.memory = VK_NULL_HANDLE;
			logFailure("vkAllocateMemory failed for an image", result);
			destroyImage(out);
			return false;
		}

		result = vkBindImageMemory(device, out.image, out.memory, 0);
		if ( result != VK_SUCCESS )
		{
			logFailure("vkBindImageMemory failed", result);
			destroyImage(out);
			return false;
		}

		VkImageViewCreateInfo viewInfo{};
		viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		viewInfo.image = out.image;
		viewInfo.viewType = (type == VK_IMAGE_TYPE_3D) ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
		viewInfo.format = format;
		viewInfo.subresourceRange.aspectMask = viewAspect;
		viewInfo.subresourceRange.baseMipLevel = 0;
		viewInfo.subresourceRange.levelCount = 1;
		viewInfo.subresourceRange.baseArrayLayer = 0;
		viewInfo.subresourceRange.layerCount = 1;

		result = vkCreateImageView(device, &viewInfo, nullptr, &out.view);
		if ( result != VK_SUCCESS )
		{
			out.view = VK_NULL_HANDLE;
			logFailure("vkCreateImageView failed", result);
			destroyImage(out);
			return false;
		}

		return true;
	}

	bool formatSupports(VkFormat format, VkFormatFeatureFlags features) const
	{
		VkFormatProperties properties{};
		vkGetPhysicalDeviceFormatProperties(physicalDevice, format, &properties);

		return (properties.optimalTilingFeatures & features) == features;
	}

	// Commands ////////////////////////////////////////////////////////////////

	// Runs fn now when no recorded command can refer to what it destroys, and
	// right after the next submission otherwise
	void defer(std::function<void()> fn)
	{
		if ( recording )
			garbage.push_back(std::move(fn));
		else
			fn();
	}

	void deferDestroy(HostBuffer buffer)
	{
		if ( buffer.buffer == VK_NULL_HANDLE && buffer.memory == VK_NULL_HANDLE )
			return;

		defer([this, buffer]() mutable { destroyHostBuffer(buffer); });
	}

	void deferDestroy(ImageResource image)
	{
		if ( image.image == VK_NULL_HANDLE && image.memory == VK_NULL_HANDLE && image.view == VK_NULL_HANDLE )
			return;

		defer([this, image]() mutable { destroyImage(image); });
	}

	bool submitAndWait(VkCommandBuffer cmd)
	{
		VkResult result = vkEndCommandBuffer(cmd);
		if ( result == VK_SUCCESS )
		{
			VkSubmitInfo submitInfo{};
			submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
			submitInfo.commandBufferCount = 1;
			submitInfo.pCommandBuffers = &cmd;

			result = vkQueueSubmit(queue, 1, &submitInfo, fence);
			if ( result == VK_SUCCESS )
			{
				result = vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
				vkResetFences(device, 1, &fence);
			}
		}

		if ( result != VK_SUCCESS )
		{
			logFailure("unable to submit commands", result);

			// Whatever happened, nothing may be left running before the
			// buffer is reused
			vkQueueWaitIdle(queue);
		}

		vkResetCommandBuffer(cmd, 0);

		return result == VK_SUCCESS;
	}

	bool beginCommands(VkCommandBuffer cmd)
	{
		VkCommandBufferBeginInfo beginInfo{};
		beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

		const VkResult result = vkBeginCommandBuffer(cmd, &beginInfo);
		if ( result != VK_SUCCESS )
		{
			logFailure("vkBeginCommandBuffer failed", result);
			return false;
		}

		return true;
	}

	// Commands that run to completion before this returns, independent of the
	// frame being recorded (they only touch resources it cannot refer to yet)
	bool runImmediate(const std::function<void(VkCommandBuffer)>& record)
	{
		if ( !beginCommands(immediateBuffer) )
			return false;

		record(immediateBuffer);

		return submitAndWait(immediateBuffer);
	}

	bool ensureRecording()
	{
		if ( recording )
			return true;

		if ( device == VK_NULL_HANDLE || !beginCommands(commandBuffer) )
			return false;

		recording = true;

		return true;
	}

	// Submits everything recorded so far and waits for it. Afterwards nothing
	// refers to the uniform arena, the descriptor sets or the garbage anymore.
	bool submit()
	{
		endPass();

		bool submitted = true;
		if ( recording )
		{
			submitted = submitAndWait(commandBuffer);
			recording = false;
		}

		for ( std::function<void()>& destroy : garbage )
			destroy();

		garbage.clear();

		if ( descriptorPool != VK_NULL_HANDLE )
			vkResetDescriptorPool(device, descriptorPool, 0);

		cachedSet = VK_NULL_HANDLE;
		arenaOffset = uniformRange;
		++epoch;

		return submitted;
	}

	// Render passes and framebuffers //////////////////////////////////////////

	// Attachments stay in their attachment layouts between passes
	VkRenderPass getRenderPass(VkFormat colorFormat, VkFormat depthFormat, bool clearColor, bool clearDepth)
	{
		const bool hasDepth = (depthFormat != VK_FORMAT_UNDEFINED);
		const RenderPassKey key(colorFormat, depthFormat, clearColor, hasDepth && clearDepth);

		auto cached = renderPasses.find(key);
		if ( cached != renderPasses.end() )
			return cached->second;

		VkAttachmentDescription attachments[2] = {};
		attachments[0].format = colorFormat;
		attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
		attachments[0].loadOp = clearColor ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
		attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		attachments[0].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		attachments[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

		attachments[1].format = depthFormat;
		attachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
		attachments[1].loadOp = clearDepth ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
		attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		attachments[1].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

		VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
		VkAttachmentReference depthRef{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};

		VkSubpassDescription subpass{};
		subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		subpass.colorAttachmentCount = 1;
		subpass.pColorAttachments = &colorRef;
		subpass.pDepthStencilAttachment = hasDepth ? &depthRef : nullptr;

		VkRenderPassCreateInfo passInfo{};
		passInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
		passInfo.attachmentCount = hasDepth ? 2 : 1;
		passInfo.pAttachments = attachments;
		passInfo.subpassCount = 1;
		passInfo.pSubpasses = &subpass;

		VkRenderPass renderPass = VK_NULL_HANDLE;
		const VkResult result = vkCreateRenderPass(device, &passInfo, nullptr, &renderPass);
		if ( result != VK_SUCCESS )
		{
			logFailure("vkCreateRenderPass failed", result);
			return VK_NULL_HANDLE;
		}

		renderPasses.emplace(key, renderPass);

		return renderPass;
	}

	// A framebuffer works with every render pass over the same formats, so
	// the load operations are not part of its key
	VkFramebuffer getFramebuffer(uint32_t targetId, const RenderTargetEntry& target, uint32_t depthId, const DepthTargetEntry* depth, VkRenderPass renderPass)
	{
		const FramebufferKey key(targetId, (depth != nullptr) ? depthId : 0);

		auto cached = framebuffers.find(key);
		if ( cached != framebuffers.end() )
			return cached->second;

		VkImageView views[2] = {target.image.view, (depth != nullptr) ? depth->image.view : VK_NULL_HANDLE};

		VkFramebufferCreateInfo framebufferInfo{};
		framebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
		framebufferInfo.renderPass = renderPass;
		framebufferInfo.attachmentCount = (depth != nullptr) ? 2 : 1;
		framebufferInfo.pAttachments = views;
		framebufferInfo.width = target.width;
		framebufferInfo.height = target.height;
		framebufferInfo.layers = 1;

		VkFramebuffer framebuffer = VK_NULL_HANDLE;
		const VkResult result = vkCreateFramebuffer(device, &framebufferInfo, nullptr, &framebuffer);
		if ( result != VK_SUCCESS )
		{
			logFailure("vkCreateFramebuffer failed", result);
			return VK_NULL_HANDLE;
		}

		framebuffers.emplace(key, framebuffer);

		return framebuffer;
	}

	// Forgets the framebuffers over a target whose image is going away
	void dropFramebuffersUsing(uint32_t id, bool depthTarget)
	{
		for ( auto it = framebuffers.begin(); it != framebuffers.end(); )
		{
			if ( (depthTarget ? it->first.second : it->first.first) != id )
			{
				++it;
				continue;
			}

			const VkFramebuffer framebuffer = it->second;
			defer([this, framebuffer]() { vkDestroyFramebuffer(device, framebuffer, nullptr); });

			it = framebuffers.erase(it);
		}
	}

	// Opens a render pass on the given targets, carrying out their pending clears
	bool beginPassOn(uint32_t targetId, RenderTargetEntry& target, uint32_t depthId, DepthTargetEntry* depth)
	{
		if ( target.image.view == VK_NULL_HANDLE || !ensureRecording() )
			return false;

		const VkFormat depthFormat = (depth != nullptr) ? depthTargetFormat : VK_FORMAT_UNDEFINED;
		const bool clearDepth = (depth != nullptr) && depth->clearPending;

		const VkRenderPass renderPass = getRenderPass(target.vkFormat, depthFormat, target.clearPending, clearDepth);
		if ( renderPass == VK_NULL_HANDLE )
			return false;

		const VkFramebuffer framebuffer = getFramebuffer(targetId, target, depthId, depth, renderPass);
		if ( framebuffer == VK_NULL_HANDLE )
			return false;

		VkClearValue clearValues[2] = {};
		clearValues[0].color = target.clearColor;
		clearValues[1].depthStencil.depth = (depth != nullptr) ? depth->clearDepth : 1.0f;
		clearValues[1].depthStencil.stencil = 0;

		VkRenderPassBeginInfo beginInfo{};
		beginInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
		beginInfo.renderPass = renderPass;
		beginInfo.framebuffer = framebuffer;
		beginInfo.renderArea.offset = {0, 0};
		beginInfo.renderArea.extent = {target.width, target.height};
		beginInfo.clearValueCount = (depth != nullptr) ? 2 : 1;
		beginInfo.pClearValues = clearValues;

		vkCmdBeginRenderPass(commandBuffer, &beginInfo, VK_SUBPASS_CONTENTS_INLINE);

		target.clearPending = false;
		if ( depth != nullptr )
			depth->clearPending = false;

		inPass = true;
		passColorFormat = target.vkFormat;
		passDepthFormat = depthFormat;
		passExtent = {target.width, target.height};

		return true;
	}

	// Opens the render pass on the bound targets if none is open. Returns false
	// when there is nothing to render to.
	bool beginPass()
	{
		if ( inPass )
			return true;

		if ( device == VK_NULL_HANDLE )
			return false;

		RenderTargetEntry* target = findRenderTarget(boundRenderTarget);
		if ( target == nullptr )
			return false;

		// Depth is optional, and unusable if it does not cover the color target
		DepthTargetEntry* depth = findDepthTarget(boundDepthTarget);
		if ( depth != nullptr && (depth->image.view == VK_NULL_HANDLE || depth->width != target->width || depth->height != target->height) )
			depth = nullptr;

		return beginPassOn(boundRenderTarget.id, *target, boundDepthTarget.id, depth);
	}

	void endPass()
	{
		if ( !inPass )
			return;

		vkCmdEndRenderPass(commandBuffer);
		inPass = false;
	}

	// Ends the pass on the bound targets. A clear that was requested but not
	// followed by a draw still has to happen, so it gets a pass of its own.
	void finishPass()
	{
		if ( !inPass )
		{
			const RenderTargetEntry* target = findRenderTarget(boundRenderTarget);
			const DepthTargetEntry* depth = findDepthTarget(boundDepthTarget);

			const bool clearPending = (target != nullptr) && (target->clearPending || (depth != nullptr && depth->clearPending));
			if ( clearPending )
				beginPass();
		}

		endPass();
	}

	// Clears a target that is not part of the open pass
	void clearUnboundTarget(uint32_t targetId, RenderTargetEntry& target)
	{
		if ( !target.clearPending || inPass )
			return;

		if ( beginPassOn(targetId, target, 0, nullptr) )
			endPass();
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
		boundVertexStride = 0;

		for ( uint32_t i = 0; i < maxTextureSlots; ++i )
		{
			boundTextures[i] = GpuTextureHandle();
			boundSamplers[i] = GpuSamplerHandle();
		}

		viewportSet = false;
	}

	// Color targets ///////////////////////////////////////////////////////////

	// An offscreen color attachment that can be copied from, left in the layout
	// that render passes expect
	bool createColorTargetImage(uint32_t width, uint32_t height, VkFormat format, ImageResource& out)
	{
		if ( !formatSupports(format, VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT) )
		{
			logFailure("the color target format cannot be rendered to");
			return false;
		}

		if ( width > limits.maxImageDimension2D || height > limits.maxImageDimension2D )
		{
			logFailure("the color target is larger than the device allows");
			return false;
		}

		if ( !createImage(VK_IMAGE_TYPE_2D, format, width, height, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
			VK_IMAGE_ASPECT_COLOR_BIT, out) )
			return false;

		const VkImage image = out.image;
		const bool ready = runImmediate([image](VkCommandBuffer cmd)
		{
			transitionImage(cmd, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
		});

		if ( !ready )
		{
			destroyImage(out);
			return false;
		}

		return true;
	}

	// Shaders and pipelines ///////////////////////////////////////////////////

	// Compiles one stage of a .glsl file to SPIR-V. Returns a null module and
	// fills errorOut with the compiler's diagnostics on failure.
	VkShaderModule compileStage(const std::string& source, const std::string& entryPoint, bool vertexStage, std::string& errorOut)
	{
		if ( device == VK_NULL_HANDLE || !shaderCompiler || !shaderCompiler->IsValid() )
		{
			errorOut = "Device is not initialized";
			return VK_NULL_HANDLE;
		}

		if ( source.empty() )
		{
			errorOut = "The shader source is empty (missing or unreadable file?)";
			return VK_NULL_HANDLE;
		}

		// The entry point becomes part of a preprocessor macro name
		const bool validName = !entryPoint.empty() && std::all_of(entryPoint.begin(), entryPoint.end(), [](unsigned char c)
		{
			return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
		});

		if ( !validName )
		{
			errorOut = "'" + entryPoint + "' is not a valid shader entry point name";
			return VK_NULL_HANDLE;
		}

		shaderc::CompileOptions options;
		options.SetTargetEnvironment(shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_1);
		options.AddMacroDefinition(vertexStage ? "VERTEX_SHADER" : "FRAGMENT_SHADER");
		options.AddMacroDefinition("ENTRY_" + entryPoint);

		// The entry point doubles as the "file name" in the diagnostics
		const shaderc::SpvCompilationResult compiled = shaderCompiler->CompileGlslToSpv(source.data(), source.size(),
			vertexStage ? shaderc_glsl_vertex_shader : shaderc_glsl_fragment_shader, entryPoint.c_str(), "main", options);

		if ( compiled.GetCompilationStatus() != shaderc_compilation_status_success )
		{
			errorOut = compiled.GetErrorMessage();
			if ( errorOut.empty() )
				errorOut = "Unable to compile entry point '" + entryPoint + "'";

			return VK_NULL_HANDLE;
		}

		const std::vector<uint32_t> spirv(compiled.cbegin(), compiled.cend());
		if ( spirv.empty() )
		{
			errorOut = "The compiler produced no code for entry point '" + entryPoint + "'";
			return VK_NULL_HANDLE;
		}

		VkShaderModuleCreateInfo moduleInfo{};
		moduleInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
		moduleInfo.codeSize = spirv.size() * sizeof(uint32_t);
		moduleInfo.pCode = spirv.data();

		VkShaderModule module = VK_NULL_HANDLE;
		const VkResult result = vkCreateShaderModule(device, &moduleInfo, nullptr, &module);
		if ( result != VK_SUCCESS )
		{
			errorOut = "vkCreateShaderModule failed for entry point '" + entryPoint + "' (VkResult " + std::to_string(static_cast<int>(result)) + ")";
			return VK_NULL_HANDLE;
		}

		return module;
	}

	// The pipeline for the bound shaders and states on the open pass, or null
	VkPipeline pipelineForPass()
	{
		bool wireframe = false;
		GpuCullMode cullMode = GpuCullMode::None;

		auto rasterIt = rasterStates.find(boundRasterState.id);
		if ( rasterIt != rasterStates.end() )
		{
			wireframe = rasterIt->second.wireframe;
			cullMode = rasterIt->second.cullMode;
		}

		// Lines can only be asked for where the driver draws them
		if ( !enabledFeatures.fillModeNonSolid )
			wireframe = false;

		// Used while no depth-stencil state is bound: less-equal, to match what
		// the renderer always asks for
		bool depthTest = true;

		auto depthIt = depthStencilStates.find(boundDepthState.id);
		if ( depthIt != depthStencilStates.end() )
			depthTest = depthIt->second;

		auto vsIt = vertexShaders.find(boundVertexShader.id);
		auto psIt = pixelShaders.find(boundPixelShader.id);
		if ( vsIt == vertexShaders.end() || psIt == pixelShaders.end() )
			return VK_NULL_HANDLE;

		// The renderer names the stride with the geometry; it is the extent of
		// the shader's vertex layout unless it says otherwise
		const uint32_t stride = (boundVertexStride != 0) ? boundVertexStride : vsIt->second.stride;

		const PipelineKey key(boundVertexShader.id, boundPixelShader.id, passColorFormat, passDepthFormat, wireframe, static_cast<int>(cullMode),
			depthTest, stride);

		auto cached = pipelines.find(key);
		if ( cached != pipelines.end() )
			return cached->second;

		// Do not rebuild (or report) a broken shader pair on every draw
		if ( failedPipelines.count(key) > 0 )
			return VK_NULL_HANDLE;

		// Load operations do not matter to a pipeline: any pass over these formats will do
		const VkRenderPass renderPass = getRenderPass(passColorFormat, passDepthFormat, false, false);
		if ( renderPass == VK_NULL_HANDLE )
			return VK_NULL_HANDLE;

		const bool hasDepth = (passDepthFormat != VK_FORMAT_UNDEFINED);

		VkPipelineShaderStageCreateInfo stages[2] = {};
		stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
		stages[0].module = vsIt->second.module;
		stages[0].pName = "main";
		stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
		stages[1].module = psIt->second.module;
		stages[1].pName = "main";

		// One interleaved stream of float vectors
		VkVertexInputBindingDescription binding{};
		binding.binding = 0;
		binding.stride = stride;
		binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

		VkPipelineVertexInputStateCreateInfo vertexInput{};
		vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
		vertexInput.vertexBindingDescriptionCount = 1;
		vertexInput.pVertexBindingDescriptions = &binding;
		vertexInput.vertexAttributeDescriptionCount = static_cast<uint32_t>(vsIt->second.attributes.size());
		vertexInput.pVertexAttributeDescriptions = vsIt->second.attributes.data();

		VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
		inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
		inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

		// Viewport and scissor are set with each draw
		VkPipelineViewportStateCreateInfo viewportState{};
		viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
		viewportState.viewportCount = 1;
		viewportState.scissorCount = 1;

		// Counter-clockwise triangles face front, as in Dx11Device (the flipped
		// viewport keeps the winding as the renderer wrote it)
		VkPipelineRasterizationStateCreateInfo raster{};
		raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
		raster.polygonMode = wireframe ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
		raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
		raster.lineWidth = 1.0f;

		switch ( cullMode )
		{
		case GpuCullMode::None:		raster.cullMode = VK_CULL_MODE_NONE;		break;
		case GpuCullMode::Front:	raster.cullMode = VK_CULL_MODE_FRONT_BIT;	break;
		case GpuCullMode::Back:		raster.cullMode = VK_CULL_MODE_BACK_BIT;	break;
		}

		VkPipelineMultisampleStateCreateInfo multisample{};
		multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
		multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

		// Depth is always written; without the depth test every fragment passes.
		// None of it means anything unless the pass has a depth attachment.
		VkPipelineDepthStencilStateCreateInfo depthStencil{};
		depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
		depthStencil.depthTestEnable = hasDepth ? VK_TRUE : VK_FALSE;
		depthStencil.depthWriteEnable = hasDepth ? VK_TRUE : VK_FALSE;
		depthStencil.depthCompareOp = depthTest ? VK_COMPARE_OP_LESS_OR_EQUAL : VK_COMPARE_OP_ALWAYS;
		depthStencil.minDepthBounds = 0.0f;
		depthStencil.maxDepthBounds = 1.0f;

		// Standard (non-premultiplied) alpha blending, as on every other backend
		VkPipelineColorBlendAttachmentState blendAttachment{};
		blendAttachment.blendEnable = VK_TRUE;
		blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
		blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		blendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
		blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
		blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		blendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
		blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

		VkPipelineColorBlendStateCreateInfo blend{};
		blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
		blend.attachmentCount = 1;
		blend.pAttachments = &blendAttachment;

		const VkDynamicState dynamicStates[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};

		VkPipelineDynamicStateCreateInfo dynamicState{};
		dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
		dynamicState.dynamicStateCount = 2;
		dynamicState.pDynamicStates = dynamicStates;

		VkGraphicsPipelineCreateInfo pipelineInfo{};
		pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
		pipelineInfo.stageCount = 2;
		pipelineInfo.pStages = stages;
		pipelineInfo.pVertexInputState = &vertexInput;
		pipelineInfo.pInputAssemblyState = &inputAssembly;
		pipelineInfo.pViewportState = &viewportState;
		pipelineInfo.pRasterizationState = &raster;
		pipelineInfo.pMultisampleState = &multisample;
		pipelineInfo.pDepthStencilState = &depthStencil;
		pipelineInfo.pColorBlendState = &blend;
		pipelineInfo.pDynamicState = &dynamicState;
		pipelineInfo.layout = pipelineLayout;
		pipelineInfo.renderPass = renderPass;
		pipelineInfo.subpass = 0;

		VkPipeline pipeline = VK_NULL_HANDLE;
		const VkResult result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline);
		if ( result != VK_SUCCESS || pipeline == VK_NULL_HANDLE )
		{
			logFailure("unable to build a pipeline for the bound shaders", result);
			failedPipelines.insert(key);
			return VK_NULL_HANDLE;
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
		{
			if ( !usesShader(it->first) )
			{
				++it;
				continue;
			}

			const VkPipeline pipeline = it->second;
			defer([this, pipeline]() { vkDestroyPipeline(device, pipeline, nullptr); });

			it = pipelines.erase(it);
		}

		for ( auto it = failedPipelines.begin(); it != failedPipelines.end(); )
			it = usesShader(*it) ? failedPipelines.erase(it) : std::next(it);
	}

	// Per-draw state //////////////////////////////////////////////////////////

	// Whether the constants of one more draw fit into the uniform arena
	bool arenaHasRoomForDraw() const
	{
		// Two blocks at most, and whatever is bound must stay inside the arena
		// for the full range that the descriptors cover
		const VkDeviceSize worstCase = 2 * alignUp(uniformRange, uniformAlignment) + uniformRange;

		return arenaOffset + worstCase <= uniformArena.size;
	}

	// Copies a constant buffer into the uniform arena (unless its current bytes
	// are already there) and returns where. An unbound buffer reads as zeros.
	uint32_t uploadConstants(GpuBufferHandle handle)
	{
		BufferEntry* entry = findBuffer(handle);
		if ( entry == nullptr || entry->usage != GpuBufferUsage::Constant || entry->constants.empty() )
			return 0;

		if ( entry->arenaEpoch == epoch && entry->arenaVersion == entry->constantsVersion )
			return entry->arenaOffset;

		const VkDeviceSize copySize = std::min<VkDeviceSize>(entry->constants.size(), uniformRange);
		const VkDeviceSize offset = alignUp(arenaOffset, uniformAlignment);

		std::memcpy(static_cast<uint8_t*>(uniformArena.mapped) + offset, entry->constants.data(), static_cast<size_t>(copySize));
		arenaOffset = offset + copySize;

		entry->arenaEpoch = epoch;
		entry->arenaVersion = entry->constantsVersion;
		entry->arenaOffset = static_cast<uint32_t>(offset);

		return entry->arenaOffset;
	}

	// The descriptor set for the bound textures: the one of the previous draw
	// when they are the same, a newly written one otherwise. Returns null when
	// the pool is exhausted (it is recycled by the next submission).
	VkDescriptorSet descriptorSetForDraw()
	{
		bool samples3D = false;
		auto psIt = pixelShaders.find(boundPixelShader.id);
		if ( psIt != pixelShaders.end() )
			samples3D = psIt->second.samples3D;

		// Every element has to be a valid descriptor, bound or not
		VkImageView views[maxTextureSlots];
		VkSampler slotSamplers[maxTextureSlots];
		VkImageLayout layouts[maxTextureSlots];

		for ( uint32_t slot = 0; slot < textureSlots; ++slot )
		{
			views[slot] = samples3D ? dummyTexture3D.view : dummyTexture2D.view;
			slotSamplers[slot] = dummySampler;
			layouts[slot] = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

			auto texIt = textures.find(boundTextures[slot].id);
			if ( texIt != textures.end() && texIt->second.image.view != VK_NULL_HANDLE )
			{
				views[slot] = texIt->second.image.view;
				layouts[slot] = texIt->second.layout;
			}

			auto smpIt = samplers.find(boundSamplers[slot].id);
			if ( smpIt != samplers.end() && smpIt->second != VK_NULL_HANDLE )
				slotSamplers[slot] = smpIt->second;
		}

		if ( cachedSet != VK_NULL_HANDLE && std::equal(views, views + textureSlots, cachedSetViews)
			&& std::equal(slotSamplers, slotSamplers + textureSlots, cachedSetSamplers)
			&& std::equal(layouts, layouts + textureSlots, cachedSetLayouts) )
			return cachedSet;

		VkDescriptorSetAllocateInfo allocInfo{};
		allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		allocInfo.descriptorPool = descriptorPool;
		allocInfo.descriptorSetCount = 1;
		allocInfo.pSetLayouts = &setLayout;

		VkDescriptorSet set = VK_NULL_HANDLE;
		if ( vkAllocateDescriptorSets(device, &allocInfo, &set) != VK_SUCCESS || set == VK_NULL_HANDLE )
			return VK_NULL_HANDLE;

		// Both constant blocks live in the arena; each draw picks its own
		// through the dynamic offsets
		VkDescriptorBufferInfo bufferInfo{};
		bufferInfo.buffer = uniformArena.buffer;
		bufferInfo.offset = 0;
		bufferInfo.range = uniformRange;

		VkDescriptorImageInfo imageInfos[maxTextureSlots] = {};
		for ( uint32_t slot = 0; slot < textureSlots; ++slot )
		{
			imageInfos[slot].sampler = slotSamplers[slot];
			imageInfos[slot].imageView = views[slot];
			imageInfos[slot].imageLayout = layouts[slot];
		}

		VkWriteDescriptorSet writes[3] = {};
		for ( uint32_t binding = 0; binding < 2; ++binding )
		{
			writes[binding].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			writes[binding].dstSet = set;
			writes[binding].dstBinding = binding;
			writes[binding].descriptorCount = 1;
			writes[binding].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
			writes[binding].pBufferInfo = &bufferInfo;
		}

		writes[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[2].dstSet = set;
		writes[2].dstBinding = 2;
		writes[2].descriptorCount = textureSlots;
		writes[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		writes[2].pImageInfo = imageInfos;

		vkUpdateDescriptorSets(device, 3, writes, 0, nullptr);

		cachedSet = set;
		std::copy(views, views + textureSlots, cachedSetViews);
		std::copy(slotSamplers, slotSamplers + textureSlots, cachedSetSamplers);
		std::copy(layouts, layouts + textureSlots, cachedSetLayouts);

		return set;
	}

	// Texture upload //////////////////////////////////////////////////////////

	// Fills a new image from initData (zeros when there is none) and leaves it
	// ready to be sampled
	bool uploadTexture(const ImageResource& image, uint32_t width, uint32_t height, uint32_t depth, uint32_t bytesPerPixel, const void* initData,
		uint32_t rowPitch, uint32_t slicePitch)
	{
		const size_t tightRow = static_cast<size_t>(width) * bytesPerPixel;
		const size_t tightSlice = tightRow * height;
		const size_t totalBytes = tightSlice * depth;

		if ( initData != nullptr && (rowPitch < tightRow || (depth > 1 && slicePitch < static_cast<size_t>(rowPitch) * height)) )
		{
			logFailure("the texture data is smaller than the texture");
			return false;
		}

		HostBuffer staging;
		if ( !createHostBuffer(totalBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, staging) )
			return false;

		// The staging copy is tightly packed, whatever the strides of the source
		uint8_t* dst = static_cast<uint8_t*>(staging.mapped);
		if ( initData == nullptr )
		{
			std::memset(dst, 0, totalBytes);
		}
		else if ( rowPitch == tightRow && (depth <= 1 || slicePitch == tightSlice) )
		{
			std::memcpy(dst, initData, totalBytes);
		}
		else
		{
			const uint8_t* src = static_cast<const uint8_t*>(initData);
			for ( uint32_t z = 0; z < depth; ++z )
			{
				for ( uint32_t y = 0; y < height; ++y )
					std::memcpy(dst + z * tightSlice + y * tightRow, src + static_cast<size_t>(z) * slicePitch + static_cast<size_t>(y) * rowPitch, tightRow);
			}
		}

		const VkImage vkImage = image.image;
		const VkBuffer stagingBuffer = staging.buffer;
		const bool uploaded = runImmediate([=](VkCommandBuffer cmd)
		{
			transitionImage(cmd, vkImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

			// A row length and image height of zero mean "tightly packed"
			VkBufferImageCopy region{};
			region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			region.imageSubresource.mipLevel = 0;
			region.imageSubresource.baseArrayLayer = 0;
			region.imageSubresource.layerCount = 1;
			region.imageExtent = {width, height, depth};

			vkCmdCopyBufferToImage(cmd, stagingBuffer, vkImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

			transitionImage(cmd, vkImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		});

		destroyHostBuffer(staging);

		return uploaded;
	}

	// Teardown ////////////////////////////////////////////////////////////////

	// Destroys everything the device still owns. Safe to call on a device that
	// was never (or only partly) initialized, and more than once.
	void destroyAll()
	{
		if ( device != VK_NULL_HANDLE )
		{
			// Nothing is submitted without being waited for, but be certain
			vkDeviceWaitIdle(device);

			// Recorded commands are simply dropped with their command buffer
			inPass = false;
			recording = false;

			for ( std::function<void()>& destroy : garbage )
				destroy();

			garbage.clear();

			for ( auto& pipeline : pipelines )
				vkDestroyPipeline(device, pipeline.second, nullptr);

			for ( auto& framebuffer : framebuffers )
				vkDestroyFramebuffer(device, framebuffer.second, nullptr);

			for ( auto& renderPass : renderPasses )
				vkDestroyRenderPass(device, renderPass.second, nullptr);

			for ( auto& shader : vertexShaders )
				vkDestroyShaderModule(device, shader.second.module, nullptr);

			for ( auto& shader : pixelShaders )
				vkDestroyShaderModule(device, shader.second.module, nullptr);

			for ( auto& sampler : samplers )
				vkDestroySampler(device, sampler.second, nullptr);

			for ( auto& texture : textures )
				destroyImage(texture.second.image);

			for ( auto& buffer : buffers )
				destroyHostBuffer(buffer.second.buffer);

			for ( auto& target : renderTargets )
			{
				destroyImage(target.second.image);
				destroyHostBuffer(target.second.staging);
			}

			for ( auto& target : depthTargets )
				destroyImage(target.second.image);

			destroyImage(dummyTexture2D);
			destroyImage(dummyTexture3D);

			if ( dummySampler != VK_NULL_HANDLE )
				vkDestroySampler(device, dummySampler, nullptr);

			destroyHostBuffer(uniformArena);

			// Destroying the pools frees their descriptor sets and command buffers
			if ( descriptorPool != VK_NULL_HANDLE )
				vkDestroyDescriptorPool(device, descriptorPool, nullptr);

			if ( pipelineLayout != VK_NULL_HANDLE )
				vkDestroyPipelineLayout(device, pipelineLayout, nullptr);

			if ( setLayout != VK_NULL_HANDLE )
				vkDestroyDescriptorSetLayout(device, setLayout, nullptr);

			if ( fence != VK_NULL_HANDLE )
				vkDestroyFence(device, fence, nullptr);

			if ( commandPool != VK_NULL_HANDLE )
				vkDestroyCommandPool(device, commandPool, nullptr);

			vkDestroyDevice(device, nullptr);
		}

		if ( instance != VK_NULL_HANDLE )
			vkDestroyInstance(instance, nullptr);

		pipelines.clear();
		failedPipelines.clear();
		framebuffers.clear();
		renderPasses.clear();
		vertexShaders.clear();
		pixelShaders.clear();
		samplers.clear();
		textures.clear();
		buffers.clear();
		renderTargets.clear();
		depthTargets.clear();
		swapChains.clear();
		rasterStates.clear();
		depthStencilStates.clear();
		rasterStateCache.clear();
		depthStencilStateCache.clear();
		garbage.clear();

		dummySampler = VK_NULL_HANDLE;
		descriptorPool = VK_NULL_HANDLE;
		cachedSet = VK_NULL_HANDLE;
		pipelineLayout = VK_NULL_HANDLE;
		setLayout = VK_NULL_HANDLE;
		fence = VK_NULL_HANDLE;
		commandBuffer = VK_NULL_HANDLE;
		immediateBuffer = VK_NULL_HANDLE;
		commandPool = VK_NULL_HANDLE;
		queue = VK_NULL_HANDLE;
		device = VK_NULL_HANDLE;
		physicalDevice = VK_NULL_HANDLE;
		instance = VK_NULL_HANDLE;

		shaderCompiler.reset();
		unbindAll();
	}

	// Initialization //////////////////////////////////////////////////////////

	bool createInstance(std::string& errorOut)
	{
		// Negative viewport heights need Vulkan 1.1 (the loader may be older)
		uint32_t loaderVersion = VK_API_VERSION_1_0;
		if ( vkEnumerateInstanceVersion(&loaderVersion) != VK_SUCCESS || loaderVersion < VK_API_VERSION_1_1 )
		{
			errorOut = "The Vulkan loader does not support Vulkan 1.1";
			return false;
		}

		VkApplicationInfo appInfo{};
		appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
		appInfo.pApplicationName = "Direct 5D Viewer";
		appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
		appInfo.pEngineName = "D3dLib";
		appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);
		appInfo.apiVersion = VK_API_VERSION_1_1;

		// Validation is opt-in, and only when the layer is there to be loaded
		const char* const validationLayer = "VK_LAYER_KHRONOS_validation";
		std::vector<const char*> layers;

		if ( envFlagSet("DIRECT5D_VULKAN_VALIDATION") )
		{
			uint32_t layerCount = 0;
			vkEnumerateInstanceLayerProperties(&layerCount, nullptr);

			std::vector<VkLayerProperties> available(layerCount);
			if ( layerCount > 0 )
				vkEnumerateInstanceLayerProperties(&layerCount, available.data());

			available.resize(std::min<size_t>(available.size(), layerCount));

			const bool found = std::any_of(available.begin(), available.end(), [validationLayer](const VkLayerProperties& layer)
			{
				return std::strcmp(layer.layerName, validationLayer) == 0;
			});

			if ( found )
				layers.push_back(validationLayer);
			else
				logFailure("validation was requested but VK_LAYER_KHRONOS_validation is not installed");
		}

		// Rendering is offscreen only, so no instance (surface) extension is needed
		VkInstanceCreateInfo instanceInfo{};
		instanceInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
		instanceInfo.pApplicationInfo = &appInfo;
		instanceInfo.enabledLayerCount = static_cast<uint32_t>(layers.size());
		instanceInfo.ppEnabledLayerNames = layers.empty() ? nullptr : layers.data();

		const VkResult result = vkCreateInstance(&instanceInfo, nullptr, &instance);
		if ( result != VK_SUCCESS )
		{
			instance = VK_NULL_HANDLE;
			errorOut = "Unable to create a Vulkan instance (VkResult " + std::to_string(static_cast<int>(result)) + "); is a Vulkan driver installed?";
			return false;
		}

		return true;
	}

	// The best device that has Vulkan 1.1 and a graphics queue: a discrete GPU,
	// then an integrated one, then a software rasterizer
	bool selectPhysicalDevice(std::string& errorOut)
	{
		uint32_t deviceCount = 0;
		VkResult result = vkEnumeratePhysicalDevices(instance, &deviceCount, nullptr);
		if ( (result != VK_SUCCESS && result != VK_INCOMPLETE) || deviceCount == 0 )
		{
			errorOut = "No Vulkan device was found (not even a software rasterizer such as Mesa lavapipe)";
			return false;
		}

		std::vector<VkPhysicalDevice> devices(deviceCount);
		result = vkEnumeratePhysicalDevices(instance, &deviceCount, devices.data());
		if ( result != VK_SUCCESS && result != VK_INCOMPLETE )
		{
			errorOut = "Unable to enumerate the Vulkan devices";
			return false;
		}

		devices.resize(std::min<size_t>(devices.size(), deviceCount));

		int bestRank = -1;
		for ( VkPhysicalDevice candidate : devices )
		{
			VkPhysicalDeviceProperties properties{};
			vkGetPhysicalDeviceProperties(candidate, &properties);
			if ( properties.apiVersion < VK_API_VERSION_1_1 )
				continue;

			uint32_t familyCount = 0;
			vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, nullptr);

			std::vector<VkQueueFamilyProperties> families(familyCount);
			if ( familyCount > 0 )
				vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, families.data());

			families.resize(std::min<size_t>(families.size(), familyCount));

			int graphicsFamily = -1;
			for ( size_t i = 0; i < families.size(); ++i )
			{
				if ( families[i].queueCount > 0 && (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0 )
				{
					graphicsFamily = static_cast<int>(i);
					break;
				}
			}

			if ( graphicsFamily < 0 )
				continue;

			const int rank = deviceTypeRank(properties.deviceType);
			if ( rank > bestRank )
			{
				bestRank = rank;
				physicalDevice = candidate;
				queueFamily = static_cast<uint32_t>(graphicsFamily);
				limits = properties.limits;
			}
		}

		if ( physicalDevice == VK_NULL_HANDLE )
		{
			errorOut = "No Vulkan 1.1 device with a graphics queue was found";
			return false;
		}

		vkGetPhysicalDeviceMemoryProperties(physicalDevice, &memoryProperties);

		return true;
	}

	bool createLogicalDevice(std::string& errorOut)
	{
		// Optional features are used where they exist and done without otherwise
		VkPhysicalDeviceFeatures supported{};
		vkGetPhysicalDeviceFeatures(physicalDevice, &supported);

		enabledFeatures = VkPhysicalDeviceFeatures{};
		enabledFeatures.fillModeNonSolid = supported.fillModeNonSolid;
		enabledFeatures.shaderSampledImageArrayDynamicIndexing = supported.shaderSampledImageArrayDynamicIndexing;

		const float queuePriority = 1.0f;

		VkDeviceQueueCreateInfo queueInfo{};
		queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
		queueInfo.queueFamilyIndex = queueFamily;
		queueInfo.queueCount = 1;
		queueInfo.pQueuePriorities = &queuePriority;

		VkDeviceCreateInfo deviceInfo{};
		deviceInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
		deviceInfo.queueCreateInfoCount = 1;
		deviceInfo.pQueueCreateInfos = &queueInfo;
		deviceInfo.pEnabledFeatures = &enabledFeatures;

		VkResult result = vkCreateDevice(physicalDevice, &deviceInfo, nullptr, &device);
		if ( result != VK_SUCCESS )
		{
			device = VK_NULL_HANDLE;
			errorOut = "Unable to create the Vulkan device (VkResult " + std::to_string(static_cast<int>(result)) + ")";
			return false;
		}

		vkGetDeviceQueue(device, queueFamily, 0, &queue);

		VkCommandPoolCreateInfo poolInfo{};
		poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
		poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
		poolInfo.queueFamilyIndex = queueFamily;

		result = vkCreateCommandPool(device, &poolInfo, nullptr, &commandPool);
		if ( result != VK_SUCCESS )
		{
			commandPool = VK_NULL_HANDLE;
			errorOut = "Unable to create the Vulkan command pool";
			return false;
		}

		VkCommandBuffer commandBuffers[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};

		VkCommandBufferAllocateInfo allocInfo{};
		allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
		allocInfo.commandPool = commandPool;
		allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		allocInfo.commandBufferCount = 2;

		result = vkAllocateCommandBuffers(device, &allocInfo, commandBuffers);
		if ( result != VK_SUCCESS )
		{
			errorOut = "Unable to allocate the Vulkan command buffers";
			return false;
		}

		commandBuffer = commandBuffers[0];
		immediateBuffer = commandBuffers[1];

		VkFenceCreateInfo fenceInfo{};
		fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;

		result = vkCreateFence(device, &fenceInfo, nullptr, &fence);
		if ( result != VK_SUCCESS )
		{
			fence = VK_NULL_HANDLE;
			errorOut = "Unable to create the Vulkan fence";
			return false;
		}

		return true;
	}

	bool createDescriptorObjects(std::string& errorOut)
	{
		// As many texture slots as the fragment stage may have (two of its
		// resources are the uniform buffers)
		textureSlots = maxTextureSlots;
		textureSlots = std::min(textureSlots, limits.maxPerStageDescriptorSamplers);
		textureSlots = std::min(textureSlots, limits.maxPerStageDescriptorSampledImages);
		textureSlots = std::min(textureSlots, limits.maxDescriptorSetSamplers);
		textureSlots = std::min(textureSlots, limits.maxDescriptorSetSampledImages);
		if ( limits.maxPerStageResources > 2 )
			textureSlots = std::min(textureSlots, limits.maxPerStageResources - 2);

		if ( textureSlots == 0 || limits.maxPerStageDescriptorUniformBuffers < 2 || limits.maxDescriptorSetUniformBuffersDynamic < 2 )
		{
			errorOut = "The Vulkan device has too few descriptors for the viewer's shaders";
			return false;
		}

		VkDescriptorSetLayoutBinding bindings[3] = {};
		bindings[0].binding = 0;
		bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
		bindings[0].descriptorCount = 1;
		bindings[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
		bindings[1].binding = 1;
		bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
		bindings[1].descriptorCount = 1;
		bindings[1].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
		bindings[2].binding = 2;
		bindings[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		bindings[2].descriptorCount = textureSlots;
		bindings[2].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

		VkDescriptorSetLayoutCreateInfo layoutInfo{};
		layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		layoutInfo.bindingCount = 3;
		layoutInfo.pBindings = bindings;

		VkResult result = vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &setLayout);
		if ( result != VK_SUCCESS )
		{
			setLayout = VK_NULL_HANDLE;
			errorOut = "Unable to create the Vulkan descriptor set layout";
			return false;
		}

		VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
		pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		pipelineLayoutInfo.setLayoutCount = 1;
		pipelineLayoutInfo.pSetLayouts = &setLayout;

		result = vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr, &pipelineLayout);
		if ( result != VK_SUCCESS )
		{
			pipelineLayout = VK_NULL_HANDLE;
			errorOut = "Unable to create the Vulkan pipeline layout";
			return false;
		}

		VkDescriptorPoolSize poolSizes[2] = {};
		poolSizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
		poolSizes[0].descriptorCount = 2 * maxDescriptorSets;
		poolSizes[1].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		poolSizes[1].descriptorCount = textureSlots * maxDescriptorSets;

		VkDescriptorPoolCreateInfo descriptorPoolInfo{};
		descriptorPoolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		descriptorPoolInfo.maxSets = maxDescriptorSets;
		descriptorPoolInfo.poolSizeCount = 2;
		descriptorPoolInfo.pPoolSizes = poolSizes;

		result = vkCreateDescriptorPool(device, &descriptorPoolInfo, nullptr, &descriptorPool);
		if ( result != VK_SUCCESS )
		{
			descriptorPool = VK_NULL_HANDLE;
			errorOut = "Unable to create the Vulkan descriptor pool";
			return false;
		}

		return true;
	}

	bool createSharedResources(std::string& errorOut)
	{
		// 32-bit float depth where there is one; every device has one of these
		for ( VkFormat candidate : {VK_FORMAT_D32_SFLOAT, VK_FORMAT_X8_D24_UNORM_PACK32, VK_FORMAT_D16_UNORM} )
		{
			if ( formatSupports(candidate, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) )
			{
				depthTargetFormat = candidate;
				break;
			}
		}

		if ( depthTargetFormat == VK_FORMAT_UNDEFINED )
		{
			errorOut = "The Vulkan device has no usable depth format";
			return false;
		}

		// The uniform arena, with its leading block of zeros
		uniformRange = std::min<VkDeviceSize>(maxUniformRange, limits.maxUniformBufferRange);
		uniformAlignment = std::max<VkDeviceSize>(limits.minUniformBufferOffsetAlignment, 16);

		if ( uniformRange == 0 || !createHostBuffer(uniformArenaSize, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, uniformArena) )
		{
			errorOut = "Unable to create the Vulkan uniform arena";
			return false;
		}

		std::memset(uniformArena.mapped, 0, static_cast<size_t>(uniformRange));
		arenaOffset = uniformRange;

		// One transparent black texel of each dimensionality for unbound slots
		const bool dummiesCreated = createImage(VK_IMAGE_TYPE_2D, VK_FORMAT_R8_UNORM, 1, 1, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
				VK_IMAGE_ASPECT_COLOR_BIT, dummyTexture2D)
			&& createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R8_UNORM, 1, 1, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
				VK_IMAGE_ASPECT_COLOR_BIT, dummyTexture3D)
			&& uploadTexture(dummyTexture2D, 1, 1, 1, 1, nullptr, 0, 0)
			&& uploadTexture(dummyTexture3D, 1, 1, 1, 1, nullptr, 0, 0);

		if ( !dummiesCreated )
		{
			errorOut = "Unable to create the Vulkan placeholder textures";
			return false;
		}

		dummySampler = createVulkanSampler(GpuFilterMode::Nearest);
		if ( dummySampler == VK_NULL_HANDLE )
		{
			errorOut = "Unable to create the Vulkan placeholder sampler";
			return false;
		}

		return true;
	}

	// Clamps to a transparent black border
	VkSampler createVulkanSampler(GpuFilterMode filter)
	{
		const VkFilter vkFilter = (filter == GpuFilterMode::Linear) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;

		VkSamplerCreateInfo samplerInfo{};
		samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
		samplerInfo.magFilter = vkFilter;
		samplerInfo.minFilter = vkFilter;
		samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
		samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
		samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
		samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
		samplerInfo.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
		samplerInfo.anisotropyEnable = VK_FALSE;
		samplerInfo.maxAnisotropy = 1.0f;
		samplerInfo.compareEnable = VK_FALSE;
		samplerInfo.compareOp = VK_COMPARE_OP_ALWAYS;
		samplerInfo.minLod = 0.0f;
		samplerInfo.maxLod = 0.0f;

		VkSampler sampler = VK_NULL_HANDLE;
		const VkResult result = vkCreateSampler(device, &samplerInfo, nullptr, &sampler);
		if ( result != VK_SUCCESS )
		{
			logFailure("vkCreateSampler failed", result);
			return VK_NULL_HANDLE;
		}

		return sampler;
	}
};

//////////////////////////////////////////////////////////////////////////
// Lifecycle
//////////////////////////////////////////////////////////////////////////

VulkanDevice::VulkanDevice()
	: impl(std::make_unique<Impl>())
{}

// Waits for the device to go idle and destroys every Vulkan object (see Impl::destroyAll)
VulkanDevice::~VulkanDevice() = default;

bool VulkanDevice::initialize(std::string& errorOut)
{
	if ( impl->device != VK_NULL_HANDLE )
		return true;

	const bool initialized = impl->createInstance(errorOut)
		&& impl->selectPhysicalDevice(errorOut)
		&& impl->createLogicalDevice(errorOut)
		&& impl->createDescriptorObjects(errorOut)
		&& impl->createSharedResources(errorOut);

	if ( !initialized )
	{
		// Leave nothing half-made behind
		impl->destroyAll();
		return false;
	}

	impl->shaderCompiler = std::make_unique<shaderc::Compiler>();
	if ( !impl->shaderCompiler->IsValid() )
	{
		errorOut = "Unable to start the shaderc GLSL compiler";
		impl->destroyAll();
		return false;
	}

	return true;
}

void VulkanDevice::flush()
{
	if ( impl->device == VK_NULL_HANDLE )
		return;

	impl->finishPass();
	impl->submit();
	impl->unbindAll();
}

//////////////////////////////////////////////////////////////////////////
// Swap chains
//////////////////////////////////////////////////////////////////////////

GpuSwapChainHandle VulkanDevice::createSwapChain(void* nativeWindowHandle, uint32_t width, uint32_t height, GpuTextureFormat format)
{
	if ( impl->device == VK_NULL_HANDLE )
		return GpuSwapChainHandle();

	if ( nativeWindowHandle != nullptr )
	{
		logFailure("window swap chains are not supported yet: only offscreen (null window handle) rendering");
		return GpuSwapChainHandle();
	}

	// Windowless: an offscreen image that is never presented
	Impl::RenderTargetEntry target;
	target.width = std::max<uint32_t>(width, 1);
	target.height = std::max<uint32_t>(height, 1);
	target.format = format;
	target.ownedBySwapChain = true;
	target.vkFormat = toVulkanFormat(format);

	if ( target.vkFormat == VK_FORMAT_UNDEFINED || isDepthFormat(format) )
	{
		logFailure("unsupported swap chain format");
		return GpuSwapChainHandle();
	}

	if ( !impl->createColorTargetImage(target.width, target.height, target.vkFormat, target.image) )
	{
		logFailure("unable to create the offscreen swap chain image");
		return GpuSwapChainHandle();
	}

	Impl::SwapChainEntry entry;
	entry.renderTarget.id = impl->newId();
	impl->renderTargets.emplace(entry.renderTarget.id, target);

	GpuSwapChainHandle handle;
	handle.id = impl->newId();
	impl->swapChains.emplace(handle.id, entry);

	return handle;
}

bool VulkanDevice::resizeSwapChain(GpuSwapChainHandle sc, uint32_t width, uint32_t height)
{
	auto scIt = impl->swapChains.find(sc.id);
	if ( scIt == impl->swapChains.end() )
		return false;

	const GpuRenderTargetHandle backBuffer = scIt->second.renderTarget;
	Impl::RenderTargetEntry* target = impl->findRenderTarget(backBuffer);
	if ( target == nullptr )
		return false;

	width = std::max<uint32_t>(width, 1);
	height = std::max<uint32_t>(height, 1);

	// Build the replacement first so that a failure leaves the old image in place
	Impl::ImageResource resized;
	if ( !impl->createColorTargetImage(width, height, target->vkFormat, resized) )
	{
		logFailure("unable to resize the offscreen swap chain image");
		return false;
	}

	// Nothing may still be rendering into the old back buffer
	if ( impl->boundRenderTarget == backBuffer )
		impl->endPass();

	impl->dropFramebuffersUsing(backBuffer.id, false);
	impl->deferDestroy(target->image);

	target->image = resized;
	target->width = width;
	target->height = height;

	return true;
}

GpuRenderTargetHandle VulkanDevice::getSwapChainRenderTarget(GpuSwapChainHandle sc)
{
	auto it = impl->swapChains.find(sc.id);
	if ( it == impl->swapChains.end() )
		return GpuRenderTargetHandle();

	return it->second.renderTarget;
}

void VulkanDevice::presentSwapChain(GpuSwapChainHandle sc, uint32_t /*syncInterval*/)
{
	auto scIt = impl->swapChains.find(sc.id);
	if ( scIt == impl->swapChains.end() )
		return;

	Impl::RenderTargetEntry* target = impl->findRenderTarget(scIt->second.renderTarget);
	if ( target == nullptr )
		return;

	// Close the frame's pass. When the back buffer is the bound target this
	// also carries out a clear that no draw followed.
	impl->finishPass();
	impl->clearUnboundTarget(scIt->second.renderTarget.id, *target);

	// An offscreen swap chain has nothing to present, but its frame is submitted all the same
	impl->submit();
}

void VulkanDevice::destroySwapChain(GpuSwapChainHandle sc)
{
	auto it = impl->swapChains.find(sc.id);
	if ( it == impl->swapChains.end() )
		return;

	const GpuRenderTargetHandle backBuffer = it->second.renderTarget;
	if ( impl->boundRenderTarget == backBuffer )
	{
		impl->endPass();
		impl->boundRenderTarget = GpuRenderTargetHandle();
	}

	auto targetIt = impl->renderTargets.find(backBuffer.id);
	if ( targetIt != impl->renderTargets.end() )
	{
		impl->dropFramebuffersUsing(backBuffer.id, false);
		impl->deferDestroy(targetIt->second.image);
		impl->deferDestroy(targetIt->second.staging);
		impl->renderTargets.erase(targetIt);
	}

	impl->swapChains.erase(it);
}

//////////////////////////////////////////////////////////////////////////
// Offscreen readback render targets
//////////////////////////////////////////////////////////////////////////

GpuRenderTargetHandle VulkanDevice::createReadbackTarget(uint32_t width, uint32_t height, GpuTextureFormat format)
{
	if ( impl->device == VK_NULL_HANDLE )
		return GpuRenderTargetHandle();

	Impl::RenderTargetEntry entry;
	entry.width = std::max<uint32_t>(width, 1);
	entry.height = std::max<uint32_t>(height, 1);
	entry.format = format;
	entry.readback = true;
	entry.vkFormat = toVulkanFormat(format);

	if ( entry.vkFormat == VK_FORMAT_UNDEFINED || isDepthFormat(format) )
	{
		logFailure("unsupported readback target format");
		return GpuRenderTargetHandle();
	}

	if ( !impl->createColorTargetImage(entry.width, entry.height, entry.vkFormat, entry.image) )
	{
		logFailure("unable to create the readback target image");
		return GpuRenderTargetHandle();
	}

	// The image is copied here, tightly packed, whenever it is read back
	const VkDeviceSize stagingSize = static_cast<VkDeviceSize>(entry.width) * entry.height * gpuFormatBytesPerPixel(format);
	if ( !impl->createHostBuffer(stagingSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT, entry.staging) )
	{
		logFailure("unable to create the readback staging buffer");
		impl->destroyImage(entry.image);
		return GpuRenderTargetHandle();
	}

	GpuRenderTargetHandle handle;
	handle.id = impl->newId();
	impl->renderTargets.emplace(handle.id, entry);

	return handle;
}

bool VulkanDevice::readbackRenderTarget(GpuRenderTargetHandle rt, std::vector<uint8_t>& outPixels)
{
	Impl::RenderTargetEntry* entry = impl->findRenderTarget(rt);
	if ( entry == nullptr || !entry->readback || entry->image.image == VK_NULL_HANDLE || entry->staging.mapped == nullptr )
		return false;

	const size_t outPitch = static_cast<size_t>(gpuFormatBytesPerPixel(entry->format)) * entry->width;
	const size_t outSize = outPitch * entry->height;
	if ( outSize == 0 || outSize > entry->staging.size )
		return false;

	// Everything drawn so far has to reach the image first
	impl->finishPass();
	impl->clearUnboundTarget(rt.id, *entry);

	if ( !impl->ensureRecording() )
		return false;

	const VkCommandBuffer cmd = impl->commandBuffer;
	transitionImage(cmd, entry->image.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

	// A row length and image height of zero mean "tightly packed"
	VkBufferImageCopy region{};
	region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	region.imageSubresource.mipLevel = 0;
	region.imageSubresource.baseArrayLayer = 0;
	region.imageSubresource.layerCount = 1;
	region.imageExtent = {entry->width, entry->height, 1};

	vkCmdCopyImageToBuffer(cmd, entry->image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, entry->staging.buffer, 1, &region);

	transitionImage(cmd, entry->image.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

	if ( !impl->submit() )
		return false;

	// Tightly packed rows, top row first (the image origin is top-left), with
	// the bytes of each pixel in the order of the target's own format (so
	// R, G, B, A for an RGBA8Unorm target and B, G, R, A for a BGRA8Unorm one),
	// as on every other backend
	outPixels.resize(outSize);
	std::memcpy(outPixels.data(), entry->staging.mapped, outSize);

	return true;
}

void VulkanDevice::destroyRenderTarget(GpuRenderTargetHandle rt)
{
	auto it = impl->renderTargets.find(rt.id);
	if ( it == impl->renderTargets.end() )
		return;

	// Back-buffer targets are destroyed with their swap chain
	if ( it->second.ownedBySwapChain )
		return;

	if ( impl->boundRenderTarget == rt )
	{
		impl->endPass();
		impl->boundRenderTarget = GpuRenderTargetHandle();
	}

	impl->dropFramebuffersUsing(rt.id, false);
	impl->deferDestroy(it->second.image);
	impl->deferDestroy(it->second.staging);
	impl->renderTargets.erase(it);
}

//////////////////////////////////////////////////////////////////////////
// Depth targets
//////////////////////////////////////////////////////////////////////////

GpuDepthTargetHandle VulkanDevice::createDepthTarget(uint32_t width, uint32_t height)
{
	if ( impl->device == VK_NULL_HANDLE )
		return GpuDepthTargetHandle();

	Impl::DepthTargetEntry entry;
	entry.width = std::max<uint32_t>(width, 1);
	entry.height = std::max<uint32_t>(height, 1);

	if ( entry.width > impl->limits.maxImageDimension2D || entry.height > impl->limits.maxImageDimension2D )
	{
		logFailure("the depth target is larger than the device allows");
		return GpuDepthTargetHandle();
	}

	if ( !impl->createImage(VK_IMAGE_TYPE_2D, impl->depthTargetFormat, entry.width, entry.height, 1, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
		VK_IMAGE_ASPECT_DEPTH_BIT, entry.image) )
	{
		logFailure("unable to create the depth target image");
		return GpuDepthTargetHandle();
	}

	// Left in the layout that render passes expect
	const VkImage image = entry.image.image;
	const bool ready = impl->runImmediate([image](VkCommandBuffer cmd)
	{
		transitionImage(cmd, image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
	});

	if ( !ready )
	{
		impl->destroyImage(entry.image);
		return GpuDepthTargetHandle();
	}

	// Its contents are undefined until the first clear
	entry.clearPending = true;
	entry.clearDepth = 1.0f;

	GpuDepthTargetHandle handle;
	handle.id = impl->newId();
	impl->depthTargets.emplace(handle.id, entry);

	return handle;
}

void VulkanDevice::destroyDepthTarget(GpuDepthTargetHandle dt)
{
	auto it = impl->depthTargets.find(dt.id);
	if ( it == impl->depthTargets.end() )
		return;

	if ( impl->boundDepthTarget == dt )
	{
		impl->endPass();
		impl->boundDepthTarget = GpuDepthTargetHandle();
	}

	impl->dropFramebuffersUsing(dt.id, true);
	impl->deferDestroy(it->second.image);
	impl->depthTargets.erase(it);
}

//////////////////////////////////////////////////////////////////////////
// Buffers
//////////////////////////////////////////////////////////////////////////

namespace
{
	VkBufferUsageFlags toVulkanBufferUsage(GpuBufferUsage usage)
	{
		return (usage == GpuBufferUsage::Index) ? VK_BUFFER_USAGE_INDEX_BUFFER_BIT : VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
	}
}

GpuBufferHandle VulkanDevice::createBuffer(GpuBufferUsage usage, GpuBufferAccess access, size_t byteSize, const void* initData)
{
	if ( impl->device == VK_NULL_HANDLE || byteSize == 0 )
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
		// Host-visible memory is written directly and needs no staging copy
		if ( !impl->createHostBuffer(byteSize, toVulkanBufferUsage(usage), entry.buffer) )
		{
			logFailure("unable to create a buffer");
			return GpuBufferHandle();
		}

		if ( initData != nullptr )
			std::memcpy(entry.buffer.mapped, initData, byteSize);
		else
			std::memset(entry.buffer.mapped, 0, byteSize);
	}

	GpuBufferHandle handle;
	handle.id = impl->newId();
	impl->buffers.emplace(handle.id, std::move(entry));

	return handle;
}

void VulkanDevice::updateBuffer(GpuBufferHandle buf, const void* data, size_t byteSize)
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

		++entry->constantsVersion;
		return;
	}

	// Draws that are already recorded keep the old contents
	if ( entry->buffer.mapped == nullptr || impl->isInUseByDraw(*entry) )
	{
		Impl::HostBuffer replacement;
		if ( !impl->createHostBuffer(entry->byteSize, toVulkanBufferUsage(entry->usage), replacement) )
		{
			logFailure("unable to replace a buffer");
			return;
		}

		impl->deferDestroy(entry->buffer);
		entry->buffer = replacement;
		entry->lastDrawEpoch = 0;
	}

	uint8_t* contents = static_cast<uint8_t*>(entry->buffer.mapped);
	std::memcpy(contents, data, copySize);
	if ( copySize < entry->byteSize )
		std::memset(contents + copySize, 0, entry->byteSize - copySize);
}

bool VulkanDevice::updateDynamicBuffer(GpuBufferHandle buf, const void* data, size_t byteSize)
{
	Impl::BufferEntry* entry = impl->findBuffer(buf);
	if ( entry == nullptr || data == nullptr )
		return false;

	if ( entry->access != GpuBufferAccess::DynamicWrite || byteSize > entry->byteSize )
		return false;

	if ( entry->usage == GpuBufferUsage::Constant )
	{
		std::memcpy(entry->constants.data(), data, byteSize);
		++entry->constantsVersion;
		return true;
	}

	// "Discard": draws that are already recorded keep the old buffer, which
	// stays alive until their command buffer has run
	if ( entry->buffer.mapped == nullptr || impl->isInUseByDraw(*entry) )
	{
		Impl::HostBuffer replacement;
		if ( !impl->createHostBuffer(entry->byteSize, toVulkanBufferUsage(entry->usage), replacement) )
		{
			logFailure("unable to replace a dynamic buffer");
			return false;
		}

		impl->deferDestroy(entry->buffer);
		entry->buffer = replacement;
		entry->lastDrawEpoch = 0;
	}

	std::memcpy(entry->buffer.mapped, data, byteSize);

	return true;
}

void VulkanDevice::destroyBuffer(GpuBufferHandle buf)
{
	auto it = impl->buffers.find(buf.id);
	if ( it == impl->buffers.end() )
		return;

	// Recorded draws may still read it
	impl->deferDestroy(it->second.buffer);
	impl->buffers.erase(it);
}

//////////////////////////////////////////////////////////////////////////
// Textures and samplers
//////////////////////////////////////////////////////////////////////////

GpuTextureHandle VulkanDevice::createTexture2D(uint32_t width, uint32_t height, GpuTextureFormat format, const void* initData, uint32_t rowPitch)
{
	if ( impl->device == VK_NULL_HANDLE || width == 0 || height == 0 )
		return GpuTextureHandle();

	if ( width > impl->limits.maxImageDimension2D || height > impl->limits.maxImageDimension2D )
	{
		logFailure("a 2D texture is larger than the device allows");
		return GpuTextureHandle();
	}

	VkFormat vkFormat = toVulkanFormat(format);
	if ( vkFormat == VK_FORMAT_UNDEFINED )
		return GpuTextureHandle();

	Impl::TextureEntry entry;

	if ( isDepthFormat(format) )
	{
		// 24-bit depth is optional; its 32-bit float sibling stands in for it.
		// Depth textures cannot be filled from memory.
		if ( !impl->formatSupports(vkFormat, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) )
			vkFormat = VK_FORMAT_D32_SFLOAT_S8_UINT;

		if ( !impl->formatSupports(vkFormat, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) )
		{
			logFailure("the device cannot sample depth-stencil textures");
			return GpuTextureHandle();
		}

		if ( !impl->createImage(VK_IMAGE_TYPE_2D, vkFormat, width, height, 1, VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, entry.image) )
		{
			logFailure("unable to create a 2D depth texture");
			return GpuTextureHandle();
		}

		const VkImage image = entry.image.image;
		const bool ready = impl->runImmediate([image](VkCommandBuffer cmd)
		{
			transitionImage(cmd, image, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
				VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
		});

		if ( !ready )
		{
			impl->destroyImage(entry.image);
			return GpuTextureHandle();
		}

		entry.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
	}
	else
	{
		if ( !impl->formatSupports(vkFormat, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) )
		{
			logFailure("the device cannot sample 2D textures of this format");
			return GpuTextureHandle();
		}

		if ( !impl->createImage(VK_IMAGE_TYPE_2D, vkFormat, width, height, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
			VK_IMAGE_ASPECT_COLOR_BIT, entry.image) )
		{
			logFailure("unable to create a 2D texture");
			return GpuTextureHandle();
		}

		if ( !impl->uploadTexture(entry.image, width, height, 1, gpuFormatBytesPerPixel(format), initData, rowPitch, 0) )
		{
			logFailure("unable to fill a 2D texture");
			impl->destroyImage(entry.image);
			return GpuTextureHandle();
		}
	}

	GpuTextureHandle handle;
	handle.id = impl->newId();
	impl->textures.emplace(handle.id, entry);

	return handle;
}

GpuTextureHandle VulkanDevice::createTexture3D(uint32_t width, uint32_t height, uint32_t depth, GpuTextureFormat format, const void* initData, uint32_t rowPitch, uint32_t slicePitch)
{
	if ( impl->device == VK_NULL_HANDLE || width == 0 || height == 0 || depth == 0 )
		return GpuTextureHandle();

	const uint32_t maxDimension = impl->limits.maxImageDimension3D;
	if ( width > maxDimension || height > maxDimension || depth > maxDimension )
	{
		logFailure("a 3D texture is larger than the device allows");
		return GpuTextureHandle();
	}

	const VkFormat vkFormat = toVulkanFormat(format);
	if ( vkFormat == VK_FORMAT_UNDEFINED || isDepthFormat(format) )
		return GpuTextureHandle();

	// (A format can be supported in 2D and still not in 3D)
	VkImageFormatProperties formatProperties{};
	const VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	if ( !impl->formatSupports(vkFormat, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)
		|| vkGetPhysicalDeviceImageFormatProperties(impl->physicalDevice, vkFormat, VK_IMAGE_TYPE_3D, VK_IMAGE_TILING_OPTIMAL, usage, 0, &formatProperties) != VK_SUCCESS )
	{
		logFailure("the device cannot sample 3D textures of this format");
		return GpuTextureHandle();
	}

	Impl::TextureEntry entry;
	entry.is3D = true;

	if ( !impl->createImage(VK_IMAGE_TYPE_3D, vkFormat, width, height, depth, usage, VK_IMAGE_ASPECT_COLOR_BIT, entry.image) )
	{
		logFailure("unable to create a 3D texture");
		return GpuTextureHandle();
	}

	if ( !impl->uploadTexture(entry.image, width, height, depth, gpuFormatBytesPerPixel(format), initData, rowPitch, slicePitch) )
	{
		logFailure("unable to fill a 3D texture");
		impl->destroyImage(entry.image);
		return GpuTextureHandle();
	}

	GpuTextureHandle handle;
	handle.id = impl->newId();
	impl->textures.emplace(handle.id, entry);

	return handle;
}

void VulkanDevice::destroyTexture(GpuTextureHandle tex)
{
	auto it = impl->textures.find(tex.id);
	if ( it == impl->textures.end() )
		return;

	// The cached descriptor set may name this texture: never hand it out again
	impl->cachedSet = VK_NULL_HANDLE;

	impl->deferDestroy(it->second.image);
	impl->textures.erase(it);
}

GpuSamplerHandle VulkanDevice::createSampler(GpuFilterMode filter)
{
	if ( impl->device == VK_NULL_HANDLE )
		return GpuSamplerHandle();

	const VkSampler sampler = impl->createVulkanSampler(filter);
	if ( sampler == VK_NULL_HANDLE )
	{
		logFailure("unable to create a sampler");
		return GpuSamplerHandle();
	}

	GpuSamplerHandle handle;
	handle.id = impl->newId();
	impl->samplers.emplace(handle.id, sampler);

	return handle;
}

void VulkanDevice::destroySampler(GpuSamplerHandle smp)
{
	auto it = impl->samplers.find(smp.id);
	if ( it == impl->samplers.end() )
		return;

	impl->cachedSet = VK_NULL_HANDLE;

	Impl* state = impl.get();
	const VkSampler sampler = it->second;
	impl->defer([state, sampler]() { vkDestroySampler(state->device, sampler, nullptr); });

	impl->samplers.erase(it);
}

//////////////////////////////////////////////////////////////////////////
// Shaders and pipeline states
//////////////////////////////////////////////////////////////////////////

GpuVertexShaderHandle VulkanDevice::compileVertexShader(const std::string& source, const std::string& entryPoint, const std::vector<GpuVertexAttribute>& layout, std::string& errorOut)
{
	Impl::VertexShaderEntry entry;

	// One interleaved stream of float vectors. Its stride is the extent of the
	// attributes, which is exactly how VertexLayout packs a vertex.
	for ( const GpuVertexAttribute& attr : layout )
	{
		const int location = attributeLocationForSemantic(attr.semantic, attr.semanticIndex);
		const VkFormat vertexFormat = toFloatVectorFormat(attr.floatCount);
		if ( location < 0 || vertexFormat == VK_FORMAT_UNDEFINED )
		{
			errorOut = "Unsupported vertex attribute '" + std::string((attr.semantic != nullptr) ? attr.semantic : "<null>")
				+ std::to_string(attr.semanticIndex) + "' for entry point '" + entryPoint + "'";
			return GpuVertexShaderHandle();
		}

		VkVertexInputAttributeDescription description{};
		description.location = static_cast<uint32_t>(location);
		description.binding = 0;
		description.format = vertexFormat;
		description.offset = attr.byteOffset;
		entry.attributes.push_back(description);

		entry.stride = std::max<uint32_t>(entry.stride, attr.byteOffset + static_cast<uint32_t>(sizeof(float)) * attr.floatCount);
	}

	entry.module = impl->compileStage(source, entryPoint, true, errorOut);
	if ( entry.module == VK_NULL_HANDLE )
		return GpuVertexShaderHandle();

	GpuVertexShaderHandle handle;
	handle.id = impl->newId();
	impl->vertexShaders.emplace(handle.id, std::move(entry));

	return handle;
}

void VulkanDevice::destroyVertexShader(GpuVertexShaderHandle vs)
{
	auto it = impl->vertexShaders.find(vs.id);
	if ( it == impl->vertexShaders.end() )
		return;

	impl->dropPipelinesUsing(vs.id, true);

	// A module is only needed to build pipelines, never by recorded commands
	vkDestroyShaderModule(impl->device, it->second.module, nullptr);
	impl->vertexShaders.erase(it);
}

GpuPixelShaderHandle VulkanDevice::compilePixelShader(const std::string& source, const std::string& entryPoint, std::string& errorOut)
{
	Impl::PixelShaderEntry entry;
	entry.module = impl->compileStage(source, entryPoint, false, errorOut);
	if ( entry.module == VK_NULL_HANDLE )
		return GpuPixelShaderHandle();

	// Decides what the texture slots that the renderer leaves unbound are
	// filled with, so that they match what the shader would sample
	entry.samples3D = (source.find("sampler3D") != std::string::npos);

	GpuPixelShaderHandle handle;
	handle.id = impl->newId();
	impl->pixelShaders.emplace(handle.id, entry);

	return handle;
}

void VulkanDevice::destroyPixelShader(GpuPixelShaderHandle ps)
{
	auto it = impl->pixelShaders.find(ps.id);
	if ( it == impl->pixelShaders.end() )
		return;

	impl->dropPipelinesUsing(ps.id, false);

	vkDestroyShaderModule(impl->device, it->second.module, nullptr);
	impl->pixelShaders.erase(it);
}

GpuRasterStateHandle VulkanDevice::getRasterizerState(bool wireframe, GpuCullMode cullMode)
{
	if ( impl->device == VK_NULL_HANDLE )
		return GpuRasterStateHandle();

	const uint32_t rasterFlags = ((wireframe ? 1u : 0u) << 2) | static_cast<uint32_t>(cullMode);

	GpuRasterStateHandle handle;

	auto cached = impl->rasterStateCache.find(rasterFlags);
	if ( cached != impl->rasterStateCache.end() )
	{
		handle.id = cached->second;
		return handle;
	}

	// Fill and cull modes are baked into the pipelines; there is no Vulkan
	// object behind a rasterizer state
	Impl::RasterState state;
	state.wireframe = wireframe;
	state.cullMode = cullMode;

	handle.id = impl->newId();
	impl->rasterStates.emplace(handle.id, state);
	impl->rasterStateCache.emplace(rasterFlags, handle.id);

	return handle;
}

GpuDepthStateHandle VulkanDevice::getDepthStencilState(bool depthTest)
{
	if ( impl->device == VK_NULL_HANDLE )
		return GpuDepthStateHandle();

	const uint32_t dsFlags = depthTest ? 1u : 0u;

	GpuDepthStateHandle handle;

	auto cached = impl->depthStencilStateCache.find(dsFlags);
	if ( cached != impl->depthStencilStateCache.end() )
	{
		handle.id = cached->second;
		return handle;
	}

	// Baked into the pipelines as well (see Impl::pipelineForPass)
	handle.id = impl->newId();
	impl->depthStencilStates.emplace(handle.id, depthTest);
	impl->depthStencilStateCache.emplace(dsFlags, handle.id);

	return handle;
}

//////////////////////////////////////////////////////////////////////////
// Commands / draw
//////////////////////////////////////////////////////////////////////////

void VulkanDevice::setViewport(const GpuViewport& vp)
{
	impl->viewport = vp;
	impl->viewportSet = (vp.width > 0.0f && vp.height > 0.0f);
}

void VulkanDevice::setRenderTargets(GpuRenderTargetHandle rt, GpuDepthTargetHandle dt)
{
	if ( impl->device == VK_NULL_HANDLE )
		return;

	if ( rt == impl->boundRenderTarget && dt == impl->boundDepthTarget )
		return;

	// The pass on the outgoing targets is over (including their pending clears)
	impl->finishPass();

	impl->boundRenderTarget = (impl->findRenderTarget(rt) != nullptr) ? rt : GpuRenderTargetHandle();
	impl->boundDepthTarget = (impl->findDepthTarget(dt) != nullptr) ? dt : GpuDepthTargetHandle();
}

void VulkanDevice::clearRenderTarget(GpuRenderTargetHandle rt, float r, float g, float b, float a)
{
	Impl::RenderTargetEntry* entry = impl->findRenderTarget(rt);
	if ( entry == nullptr )
		return;

	// A clear starts a new pass on the target; whatever follows loads from it
	if ( impl->boundRenderTarget == rt )
		impl->endPass();

	entry->clearPending = true;
	entry->clearColor.float32[0] = r;
	entry->clearColor.float32[1] = g;
	entry->clearColor.float32[2] = b;
	entry->clearColor.float32[3] = a;
}

void VulkanDevice::clearDepthTarget(GpuDepthTargetHandle dt, float depth)
{
	Impl::DepthTargetEntry* entry = impl->findDepthTarget(dt);
	if ( entry == nullptr )
		return;

	if ( impl->boundDepthTarget == dt )
		impl->endPass();

	entry->clearPending = true;
	entry->clearDepth = std::min(std::max(depth, 0.0f), 1.0f);
}

void VulkanDevice::setVertexShader(GpuVertexShaderHandle vs, GpuBufferHandle vsConstBuffer)
{
	// Triangle lists are the only topology; it is part of every pipeline
	impl->boundVertexShader = vs;
	impl->boundVertexConsts = vsConstBuffer;
}

void VulkanDevice::setPixelShader(GpuPixelShaderHandle ps)
{
	impl->boundPixelShader = ps;
}

void VulkanDevice::setPixelConstantBuffer(GpuBufferHandle psConstBuffer)
{
	impl->boundPixelConsts = psConstBuffer;
}

void VulkanDevice::setPixelTexturesAndSamplers(uint32_t startSlot, const GpuTextureHandle* textureHandles, const GpuSamplerHandle* samplerHandles, uint32_t count)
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

void VulkanDevice::setRasterizerState(GpuRasterStateHandle state)
{
	impl->boundRasterState = state;
}

void VulkanDevice::setDepthStencilState(GpuDepthStateHandle state)
{
	impl->boundDepthState = state;
}

void VulkanDevice::setGeometry(GpuBufferHandle vb, uint32_t stride, GpuBufferHandle ib)
{
	impl->boundVertexBuffer = vb;
	impl->boundVertexStride = stride;
	impl->boundIndexBuffer = ib;
}

void VulkanDevice::drawIndexed(uint32_t indexCount)
{
	if ( impl->device == VK_NULL_HANDLE || indexCount == 0 )
		return;

	Impl::BufferEntry* vertexBuffer = impl->findBuffer(impl->boundVertexBuffer);
	Impl::BufferEntry* indexBuffer = impl->findBuffer(impl->boundIndexBuffer);
	if ( vertexBuffer == nullptr || vertexBuffer->buffer.buffer == VK_NULL_HANDLE || indexBuffer == nullptr || indexBuffer->buffer.buffer == VK_NULL_HANDLE )
		return;

	// Never read indices past the end of the index buffer
	if ( static_cast<size_t>(indexCount) * sizeof(uint32_t) > indexBuffer->byteSize )
		return;

	// The draw's constants and descriptor set come out of storage that is
	// recycled by a submission. When either has run out, submit what is
	// recorded (the pass simply continues afterwards) and take them fresh.
	VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
	for ( int attempt = 0; attempt < 2 && descriptorSet == VK_NULL_HANDLE; ++attempt )
	{
		if ( impl->arenaHasRoomForDraw() )
			descriptorSet = impl->descriptorSetForDraw();

		if ( descriptorSet == VK_NULL_HANDLE )
			impl->submit();
	}

	if ( descriptorSet == VK_NULL_HANDLE )
	{
		logFailure("unable to allocate a descriptor set for a draw");
		return;
	}

	if ( !impl->beginPass() )
		return;

	const VkPipeline pipeline = impl->pipelineForPass();
	if ( pipeline == VK_NULL_HANDLE )
		return;

	const VkCommandBuffer cmd = impl->commandBuffer;

	// Draws are few, so the complete state is simply set for every draw
	vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);

	// The renderer's clip space has y pointing up (as in Direct3D); a viewport
	// of negative height, anchored at its bottom edge, turns Vulkan's around
	GpuViewport vp = impl->viewport;
	if ( !impl->viewportSet )
		vp = GpuViewport{0.0f, 0.0f, static_cast<float>(impl->passExtent.width), static_cast<float>(impl->passExtent.height), 0.0f, 1.0f};

	VkViewport viewport{};
	viewport.x = vp.x;
	viewport.y = vp.y + vp.height;
	viewport.width = vp.width;
	viewport.height = -vp.height;
	viewport.minDepth = std::min(std::max(vp.minDepth, 0.0f), 1.0f);
	viewport.maxDepth = std::min(std::max(vp.maxDepth, 0.0f), 1.0f);
	vkCmdSetViewport(cmd, 0, 1, &viewport);

	VkRect2D scissor{};
	scissor.offset = {0, 0};
	scissor.extent = impl->passExtent;
	vkCmdSetScissor(cmd, 0, 1, &scissor);

	// Constants are copied now, so the renderer is free to rewrite them for the next draw
	const uint32_t dynamicOffsets[2] = {impl->uploadConstants(impl->boundVertexConsts), impl->uploadConstants(impl->boundPixelConsts)};
	vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, impl->pipelineLayout, 0, 1, &descriptorSet, 2, dynamicOffsets);

	const VkDeviceSize vertexOffset = 0;
	vkCmdBindVertexBuffers(cmd, 0, 1, &vertexBuffer->buffer.buffer, &vertexOffset);
	vkCmdBindIndexBuffer(cmd, indexBuffer->buffer.buffer, 0, VK_INDEX_TYPE_UINT32);

	vkCmdDrawIndexed(cmd, indexCount, 1, 0, 0, 0);

	// These contents now belong to a recorded draw (see updateDynamicBuffer)
	vertexBuffer->lastDrawEpoch = impl->epoch;
	indexBuffer->lastDrawEpoch = impl->epoch;
}

// The platform default wherever this backend is compiled in (see the backend
// selection in D3dLib's CMakeLists.txt)
std::unique_ptr<IGpuDevice> createDefaultGpuDevice()
{
	return std::make_unique<VulkanDevice>();
}
