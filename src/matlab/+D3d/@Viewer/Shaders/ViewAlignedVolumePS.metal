////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

// Metal port of ViewAlignedVolumePS.hlsl: composites the channels of a volume
// through their quadratic transfer functions, with optional gradient lighting
// and depth attenuation. The channel count is substituted into the source by
// the renderer before it is compiled. Inputs must stay in step with the
// VS_OUTPUT of ViewAlignedVS.metal.
//
// Conventions shared by every Metal shader of the viewer (see Rhi/MetalDevice.mm):
//  - Vertex attributes: POSITION = attribute(0), NORMAL = attribute(1),
//    TEXCOORD = attribute(2), COLOR0 = attribute(3), COLOR1 = attribute(4).
//    Positions are stored as three floats; Metal supplies w = 1.
//  - Vertex stage: the transform constants are buffer(0) (HLSL register b0).
//  - Fragment stage: the material constants are buffer(1) (HLSL register b1),
//    textures and samplers start at texture(0) / sampler(0).
//  - The renderer uploads the TRANSPOSE of each column-vector transform, so a
//    position is transformed as (rowVector * matrix), exactly like the HLSL
//    mul(Pos, World).
//  - Clip-space depth is [0, 1], as in Direct3D.

#include <metal_stdlib>

using namespace metal;

struct PSConstantBuffer
{
	float4 flags;
	float4 transferFunctions[$NUM_CHAN];
	float4 ranges[$NUM_CHAN];
	float4 channelColor[$NUM_CHAN];
	float4 gradientSampleDirection[3];
};

struct PS_INPUT
{
	float4 Pos [[position]];
	float3 TextureUV [[user(texcoord0)]];
	float3 Dpth [[user(texcoord1)]];
};

fragment float4 ViewAlignedVolumePS( PS_INPUT input [[stage_in]],
	constant PSConstantBuffer& cb [[buffer(1)]],
	array<texture3d<float>, $NUM_CHAN> g_txDiffuse [[texture(0)]],
	array<sampler, $NUM_CHAN> g_samLinear [[sampler(0)]] )
{
	float4 color = float4(0.0f, 0.0f, 0.0f, 0.0f);

	float4 mainLightDir = float4(-0.5774f, -0.5774f, 0.5774f, 0.0f);
	float3 unlitComposite = float3(0.0f, 0.0f, 0.0f);
	float3 alphaComposite = float3(0.0f, 0.0f, 0.0f);

	float3 grad;

	float maxIntensity = 0.0f;

	for (int i=0; i<$NUM_CHAN; ++i)
	{
		float intensity = g_txDiffuse[i].sample( g_samLinear[i], input.TextureUV ).r;
		intensity = clamp(intensity, cb.ranges[i].x, cb.ranges[i].y);
		intensity = cb.transferFunctions[i].x*intensity*intensity+cb.transferFunctions[i].y*intensity+cb.transferFunctions[i].z;
		if (intensity < 0.01f || cb.channelColor[i].a < 0.01f)
		{
			intensity = 0.0f;
		}
		maxIntensity = max(intensity, maxIntensity);

		float lightMod = 1.0f;
		if ( cb.flags.x > 0.0f )
		{
			// Central differences along the volume's axes
			float3 xDir = cb.gradientSampleDirection[0].xyz;
			float3 yDir = cb.gradientSampleDirection[1].xyz;
			float3 zDir = cb.gradientSampleDirection[2].xyz;

			grad.x = g_txDiffuse[i].sample(g_samLinear[i], input.TextureUV+xDir).r -
				g_txDiffuse[i].sample(g_samLinear[i], input.TextureUV-xDir).r;
			grad.y = g_txDiffuse[i].sample(g_samLinear[i], input.TextureUV+yDir).r -
				g_txDiffuse[i].sample(g_samLinear[i], input.TextureUV-yDir).r;
			grad.z = g_txDiffuse[i].sample(g_samLinear[i], input.TextureUV+zDir).r -
				g_txDiffuse[i].sample(g_samLinear[i], input.TextureUV-zDir).r;

			// A flat neighborhood has no gradient: never normalize a zero vector
			float gradLen = length(grad);
			if ( gradLen > 1e-6f )
				grad = grad / gradLen;
			else
				grad = float3(0.0f, 0.0f, 0.0f);

			float ambientLight = 0.45f;
			lightMod = saturate(dot(grad, mainLightDir.xyz)*2.0f*(1.0f-ambientLight) + ambientLight);
		}

		color.rgb += (lightMod*intensity*cb.channelColor[i].rgb);
		unlitComposite += intensity*cb.channelColor[i].rgb;
		alphaComposite += intensity*cb.channelColor[i].rgb*cb.channelColor[i].a/2.0f;
	}

	float maxComponent = max(max(unlitComposite.r, unlitComposite.g), unlitComposite.b);
	float maxAlpha = max(max(alphaComposite.r, alphaComposite.g), alphaComposite.b);
	if ( maxComponent != 0.0f )
	{
		color.rgb /= maxComponent;
		color.rgb *= maxIntensity;
	}

	if ( maxAlpha != 0.0f )
	{
		color.a = maxAlpha;
	}
	else
	{
		color.a = 0.0f;
	}

	if ( cb.flags.y > 0.0f )
	{
		float distMult = (input.Dpth.z <= 0.0f) ? (1.0f) : (1.0f-input.Dpth.z);
		color.r *= distMult;
		color.g *= distMult;
		color.b *= distMult;
		color.a *= distMult;
	}

	return color;
}
