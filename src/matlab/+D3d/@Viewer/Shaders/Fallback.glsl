////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

// Vulkan GLSL port of Fallback.hlsl: the shaders drawn in place of one that
// failed to compile (a red checkerboard), one vertex entry point per vertex
// layout.
//
// Conventions shared by every Vulkan GLSL shader of the viewer (see
// Rhi/VulkanDevice.cpp):
//  - One file holds both stages. The device compiles it with VERTEX_SHADER or
//    FRAGMENT_SHADER defined, plus ENTRY_<entryPoint> for the entry point that
//    the renderer asked for (the SPIR-V entry point itself is always main). An
//    entry point that the file does not have is a compile error, exactly as it
//    is in HLSL and Metal.
//  - Vertex attributes: POSITION = location 0, NORMAL = location 1,
//    TEXCOORD = location 2, COLOR0 = location 3, COLOR1 = location 4.
//  - Descriptor set 0: binding 0 holds the transform constants (HLSL register
//    b0), binding 1 the material constants (HLSL register b1), and binding 2
//    the textures with their samplers, starting at slot 0.
//  - The renderer uploads the TRANSPOSE of each column-vector transform, so a
//    position is transformed as (rowVector * matrix), exactly like the HLSL
//    mul(Pos, World).
//  - Clip-space depth is [0, 1], as in Direct3D. Clip-space y points up, also
//    as in Direct3D: the device flips the viewport instead of the shaders.
//  - Every vertex shader writes the same set of varyings, so that any of them
//    can be paired with the fallback fragment shader:
//      location 0: normal             location 3: texture coordinate
//      location 1: color              location 4: view-aligned slice position
//      location 2: back color         location 5, 6: clip distances
//    A vertex shader may leave out the ones that only its own fragment shader
//    would read, but always writes the normal and the clip distances.
//  - Clip distances are the eight values that the HLSL shaders write to
//    SV_ClipDistance. They travel as two ordinary varyings and the fragment
//    shader discards wherever one is negative, which gives the same picture
//    as clipping and does not depend on the optional shaderClipDistance
//    device feature.

#version 450

#ifdef VERTEX_SHADER

// The entry points only differ in whether their vertex layout has a normal
#if defined(ENTRY_FallbackVS_PN) || defined(ENTRY_FallbackVS_PNT) || defined(ENTRY_FallbackVS_PNC) \
	|| defined(ENTRY_FallbackVS_PNTC) || defined(ENTRY_FallbackVS_PNTCC)
#define FALLBACK_HAS_NORMAL 1
#elif defined(ENTRY_FallbackVS_P) || defined(ENTRY_FallbackVS_PT) || defined(ENTRY_FallbackVS_PTC) \
	|| defined(ENTRY_FallbackVS_PTCC)
#define FALLBACK_HAS_NORMAL 0
#else
#error "Fallback.glsl has no such vertex shader entry point"
#endif

layout(set = 0, binding = 0, std140) uniform VSConstantBuffer
{
	mat4 World;
	mat4 View;
	mat4 Projection;

	vec4 depthPeelPlanes;
};

layout(location = 0) in vec3 inPos;
#if FALLBACK_HAS_NORMAL
layout(location = 1) in vec3 inNormal;
#endif

layout(location = 0) out vec3 vNormal;
layout(location = 5) out vec4 vClip0;
layout(location = 6) out vec4 vClip1;

void main()
{
	// Model -> clip space
	vec4 pos = vec4(inPos, 1.0) * World;
	pos = pos * View;
	pos = pos * Projection;

	gl_Position = pos;

#if FALLBACK_HAS_NORMAL
	// Rotates (and scales) the normal by the upper 3x3 of the world transform
	vNormal = inNormal * mat3(World);
#else
	vNormal = vec3(0.0);
#endif

	// Nothing is clipped
	vClip0 = vec4(1.0);
	vClip1 = vec4(1.0);
}

#endif // VERTEX_SHADER

#ifdef FRAGMENT_SHADER

#ifndef ENTRY_FallbackPS
#error "Fallback.glsl has no such fragment shader entry point"
#endif

layout(location = 0) in vec3 vNormal;
layout(location = 5) in vec4 vClip0;
layout(location = 6) in vec4 vClip1;

layout(location = 0) out vec4 outColor;

// Stands in for clipping against the eight clip distances
void discardClipped()
{
	if ( any(lessThan(vClip0, vec4(0.0))) || any(lessThan(vClip1, vec4(0.0))) )
		discard;
}

void main()
{
	// The vertex shader this is standing in next to may clip
	discardClipped();

	vec4 mainLightDir = vec4(-0.5774, -0.5774, 0.5774, 0.0);

	float pxChkX = mod(floor(gl_FragCoord.x / 10.0), 2.0);
	float pxChkY = mod(floor(gl_FragCoord.y / 10.0), 2.0);

	vec3 color = abs(pxChkX-pxChkY) * vec3(1.0, 0.1, 0.1);

	float lightInt = 0.7*dot(-vNormal, mainLightDir.xyz);
	lightInt = clamp(lightInt, 0.0, 1.0) + 0.3;

	outColor = vec4(color * lightInt, 1.0);
}

#endif // FRAGMENT_SHADER
