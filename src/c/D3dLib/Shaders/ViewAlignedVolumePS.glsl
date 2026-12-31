////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

// Vulkan GLSL port of ViewAlignedVolumePS.hlsl: composites the channels of a
// volume through their quadratic transfer functions, with optional gradient
// lighting and depth attenuation. The channel count is substituted into the
// source by the renderer before it is compiled. Inputs must stay in step with
// the outputs of ViewAlignedVS.glsl.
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
#error "ViewAlignedVolumePS.glsl has no vertex shader"
#endif

#ifdef FRAGMENT_SHADER

#ifndef ENTRY_ViewAlignedVolumePS
#error "ViewAlignedVolumePS.glsl has no such fragment shader entry point"
#endif

layout(set = 0, binding = 1, std140) uniform PSConstantBuffer
{
	vec4 flags;
	vec4 transferFunctions[$NUM_CHAN];
	vec4 ranges[$NUM_CHAN];
	vec4 channelColor[$NUM_CHAN];
	vec4 gradientSampleDirection[3];
};

// One volume texture (with its sampler) per channel
layout(set = 0, binding = 2) uniform sampler3D g_txDiffuse[$NUM_CHAN];

layout(location = 3) in vec3 vTextureUV;
layout(location = 4) in vec3 vDpth;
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
	discardClipped();

	vec4 color = vec4(0.0);

	vec4 mainLightDir = vec4(-0.5774, -0.5774, 0.5774, 0.0);
	vec3 unlitComposite = vec3(0.0);
	vec3 alphaComposite = vec3(0.0);

	vec3 grad;

	float maxIntensity = 0.0;

	for (int i=0; i<$NUM_CHAN; ++i)
	{
		float intensity = texture(g_txDiffuse[i], vTextureUV).r;
		intensity = clamp(intensity, ranges[i].x, ranges[i].y);
		intensity = transferFunctions[i].x*intensity*intensity+transferFunctions[i].y*intensity+transferFunctions[i].z;
		if (intensity < 0.01 || channelColor[i].a < 0.01)
		{
			intensity = 0.0;
		}
		maxIntensity = max(intensity, maxIntensity);

		float lightMod = 1.0;
		if ( flags.x > 0.0 )
		{
			// Central differences along the volume's axes
			vec3 xDir = gradientSampleDirection[0].xyz;
			vec3 yDir = gradientSampleDirection[1].xyz;
			vec3 zDir = gradientSampleDirection[2].xyz;

			grad.x = texture(g_txDiffuse[i], vTextureUV+xDir).r - texture(g_txDiffuse[i], vTextureUV-xDir).r;
			grad.y = texture(g_txDiffuse[i], vTextureUV+yDir).r - texture(g_txDiffuse[i], vTextureUV-yDir).r;
			grad.z = texture(g_txDiffuse[i], vTextureUV+zDir).r - texture(g_txDiffuse[i], vTextureUV-zDir).r;

			// A flat neighborhood has no gradient: never normalize a zero vector
			float gradLen = length(grad);
			if ( gradLen > 1e-6 )
				grad = grad / gradLen;
			else
				grad = vec3(0.0);

			float ambientLight = 0.45;
			lightMod = clamp(dot(grad, mainLightDir.xyz)*2.0*(1.0-ambientLight) + ambientLight, 0.0, 1.0);
		}

		color.rgb += (lightMod*intensity*channelColor[i].rgb);
		unlitComposite += intensity*channelColor[i].rgb;
		alphaComposite += intensity*channelColor[i].rgb*channelColor[i].a/2.0;
	}

	float maxComponent = max(max(unlitComposite.r, unlitComposite.g), unlitComposite.b);
	float maxAlpha = max(max(alphaComposite.r, alphaComposite.g), alphaComposite.b);
	if ( maxComponent != 0.0 )
	{
		color.rgb /= maxComponent;
		color.rgb *= maxIntensity;
	}

	if ( maxAlpha != 0.0 )
	{
		color.a = maxAlpha;
	}
	else
	{
		color.a = 0.0;
	}

	if ( flags.y > 0.0 )
	{
		float distMult = (vDpth.z <= 0.0) ? (1.0) : (1.0-vDpth.z);
		color *= distMult;
	}

	outColor = color;
}

#endif // FRAGMENT_SHADER
