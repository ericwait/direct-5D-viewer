////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

// Vulkan GLSL port of ViewAlignedVS.hlsl: the vertex shader of the view-aligned
// slices that the volume is drawn on. Outputs must stay in step with the inputs
// of ViewAlignedVolumePS.glsl.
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

#ifndef ENTRY_ViewAlignedVS_PT
#error "ViewAlignedVS.glsl has no such vertex shader entry point"
#endif

layout(set = 0, binding = 0, std140) uniform VSConstantBuffer
{
	mat4 World;
	mat4 View;
	mat4 Projection;

	vec4 depthPeelPlanes;
};

layout(location = 0) in vec3 inPos;
layout(location = 2) in vec3 inTextureUV;

// The normal is not used by the volume shader itself; it is there (as zero) so
// the fallback fragment shader can be paired with this vertex shader.
layout(location = 0) out vec3 vNormal;
layout(location = 3) out vec3 vTextureUV;
layout(location = 4) out vec3 vDpth;
layout(location = 5) out vec4 vClip0;
layout(location = 6) out vec4 vClip1;

void main()
{
	// World carries the slice's view-aligned position into volume texture space
	vec3 textureUV = (vec4(inTextureUV, 1.0) * World).xyz;

	// Clip to the unit texture cube and to the front and back peel planes
	vClip0 = vec4(textureUV, inPos.z-depthPeelPlanes.x);
	vClip1 = vec4(vec3(1.0)-textureUV, depthPeelPlanes.y-inPos.z);

	vec4 pos = vec4(inPos, 1.0) * View;
	pos = pos * Projection;

	gl_Position = pos;

	vTextureUV = textureUV;
	vDpth = inPos;
	vNormal = vec3(0.0);
}

#endif // VERTEX_SHADER

#ifdef FRAGMENT_SHADER
#error "ViewAlignedVS.glsl has no fragment shader"
#endif
