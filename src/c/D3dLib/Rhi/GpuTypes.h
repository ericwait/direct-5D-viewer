////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

// Portable GPU value types shared by the renderer and every IGpuDevice backend.
// This header must never include an OS or graphics API header.

#pragma once

#include <cstdint>

// Typed opaque handle to a resource owned by an IGpuDevice. An id of 0 is the
// empty handle. Handles are plain values: copying one does not share or extend
// the lifetime of the resource, and only the device that issued it can use it.
template <typename Tag>
struct GpuHandle
{
	uint32_t id = 0;

	explicit operator bool() const { return id != 0; }
	bool operator==(const GpuHandle& other) const { return id == other.id; }
	bool operator!=(const GpuHandle& other) const { return id != other.id; }
};

using GpuBufferHandle = GpuHandle<struct GpuBufferTag>;
using GpuTextureHandle = GpuHandle<struct GpuTextureTag>;
using GpuSamplerHandle = GpuHandle<struct GpuSamplerTag>;
using GpuRenderTargetHandle = GpuHandle<struct GpuRenderTargetTag>;
using GpuDepthTargetHandle = GpuHandle<struct GpuDepthTargetTag>;
using GpuSwapChainHandle = GpuHandle<struct GpuSwapChainTag>;
using GpuVertexShaderHandle = GpuHandle<struct GpuVertexShaderTag>;
using GpuPixelShaderHandle = GpuHandle<struct GpuPixelShaderTag>;
using GpuRasterStateHandle = GpuHandle<struct GpuRasterStateTag>;
using GpuDepthStateHandle = GpuHandle<struct GpuDepthStateTag>;

enum class GpuTextureFormat
{
	R8Unorm,
	R16Unorm,
	R32Float,
	RGBA8Unorm,
	BGRA8Unorm,
	D24UnormS8Uint
};

// Size in bytes of one texel of the given format
inline uint32_t gpuFormatBytesPerPixel(GpuTextureFormat format)
{
	switch ( format )
	{
	case GpuTextureFormat::R8Unorm:			return 1;
	case GpuTextureFormat::R16Unorm:		return 2;
	case GpuTextureFormat::R32Float:		return 4;
	case GpuTextureFormat::RGBA8Unorm:		return 4;
	case GpuTextureFormat::BGRA8Unorm:		return 4;
	case GpuTextureFormat::D24UnormS8Uint:	return 4;
	}

	return 0;
}

enum class GpuBufferUsage
{
	Vertex,
	Index,
	Constant
};

enum class GpuBufferAccess
{
	Immutable,		// Contents fixed at creation (initial data required)
	Default,		// Whole-buffer updates through updateBuffer()
	DynamicWrite	// Frequent CPU rewrites through updateDynamicBuffer()
};

enum class GpuFilterMode
{
	Nearest,
	Linear
};

enum class GpuCullMode
{
	None = 1,
	Front = 2,
	Back = 3
};

// One per-vertex input of a vertex shader. Every attribute is a run of 32-bit
// floats in a single interleaved vertex stream.
struct GpuVertexAttribute
{
	const char* semantic;		// Must outlive the compileVertexShader() call
	uint32_t semanticIndex;
	uint32_t floatCount;		// 1 to 4
	uint32_t byteOffset;		// From the start of a vertex
};

struct GpuViewport
{
	float x;
	float y;
	float width;
	float height;
	float minDepth;
	float maxDepth;
};
