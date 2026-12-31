////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

// Metal port of StaticColorShader.hlsl: per-vertex colored polygons with one
// directional light, clipped by the front and back peel planes.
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

struct VSConstantBuffer
{
	float4x4 World;
	float4x4 View;
	float4x4 Projection;

	float4 depthPeelPlanes;
};

struct PSConstantBuffer
{
	float4 flags;
	float4 colorModifier;
};

struct VS_INPUT_PNC
{
	float4 Pos [[attribute(0)]];
	float3 Normal [[attribute(1)]];
	float4 Color [[attribute(3)]];
};

// The HLSL version declares float4 clipPlane[2] : SV_ClipDistance, which is
// eight clip distances; they are listed here in the same order.
struct VS_OUTPUT
{
	float4 Pos [[position]];
	float3 Normal [[user(normal)]];
	float4 Color [[user(color0)]];
	float clipPlane [[clip_distance]] [8];
};

// What the fragment stage reads back (clip distances are consumed by the rasterizer)
struct PS_INPUT
{
	float4 Pos [[position]];
	float3 Normal [[user(normal)]];
	float4 Color [[user(color0)]];
};

vertex VS_OUTPUT StaticColorVS_PNC( VS_INPUT_PNC input [[stage_in]], constant VSConstantBuffer& cb [[buffer(0)]] )
{
	VS_OUTPUT output;

	output.Pos = input.Pos * cb.World;

	// Keep what lies between the front and back peel planes (world-space z)
	output.clipPlane[0] = 0.0f;
	output.clipPlane[1] = 0.0f;
	output.clipPlane[2] = 0.0f;
	output.clipPlane[3] = output.Pos.z-cb.depthPeelPlanes.x;
	output.clipPlane[4] = 0.0f;
	output.clipPlane[5] = 0.0f;
	output.clipPlane[6] = 0.0f;
	output.clipPlane[7] = cb.depthPeelPlanes.y-output.Pos.z;

	output.Pos = output.Pos * cb.View;
	output.Pos = output.Pos * cb.Projection;

	output.Normal = input.Normal * float3x3(cb.World[0].xyz, cb.World[1].xyz, cb.World[2].xyz);
	output.Color = input.Color;

	return output;
}

fragment float4 StaticColorPS( PS_INPUT input [[stage_in]], constant PSConstantBuffer& cb [[buffer(1)]] )
{
	float4 mainLightDir = float4(-0.5774f, -0.5774f, 0.5774f, 0.0f);
	float3 cval = input.Color.xyz;

	if ( cb.flags.x > 0.0f )
	{
		float lightInt = 0.7f*dot(-input.Normal, mainLightDir.xyz);
		lightInt = saturate(lightInt) + 0.3f;
		cval *= lightInt;
	}

	return float4(cval.x, cval.y, cval.z, input.Color.w) * cb.colorModifier;
}
