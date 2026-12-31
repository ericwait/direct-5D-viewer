////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

// Metal port of TextShader.hlsl: screen-space quads that blend a foreground
// and a background color by the coverage stored in the font atlas.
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

struct VS_INPUT_PTCC
{
	float4 Pos [[attribute(0)]];
	float3 TexUV [[attribute(2)]];
	float4 FgColor [[attribute(3)]];
	float4 BgColor [[attribute(4)]];
};

// Normal is not used by the text shader itself; it is there (as zero) so the
// fallback pixel shader can still be linked against this vertex shader.
struct VS_OUTPUT
{
	float4 Pos [[position]];
	float2 TexUV [[user(texcoord0)]];
	float4 FgColor [[user(color0)]];
	float4 BgColor [[user(color1)]];
	float3 Normal [[user(normal)]];
};

struct PS_INPUT
{
	float4 Pos [[position]];
	float2 TexUV [[user(texcoord0)]];
	float4 FgColor [[user(color0)]];
	float4 BgColor [[user(color1)]];
};

vertex VS_OUTPUT TextQuadVS_PTCC( VS_INPUT_PTCC input [[stage_in]], constant VSConstantBuffer& cb [[buffer(0)]] )
{
	VS_OUTPUT output;

	output.Pos = input.Pos * cb.World;
	output.Pos = output.Pos * cb.View;
	output.Pos = output.Pos * cb.Projection;

	output.TexUV = input.TexUV.xy;
	output.FgColor = input.FgColor;
	output.BgColor = input.BgColor;
	output.Normal = float3(0.0f, 0.0f, 0.0f);

	return output;
}

fragment float4 TextQuadPS( PS_INPUT input [[stage_in]],
	texture2d<float> textAtlas [[texture(0)]],
	sampler textSampler [[sampler(0)]] )
{
	float alpha = textAtlas.sample(textSampler, input.TexUV).r;

	// Just alpha-blend foreground and background colors
	return alpha * input.FgColor + (1.0f-alpha) * input.BgColor;
}
