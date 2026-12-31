////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

// Metal port of Fallback.hlsl: the shaders drawn in place of one that failed
// to compile (a red checkerboard), one vertex shader per vertex layout.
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

struct VS_OUTPUT
{
	float4 Pos [[position]];
	float3 Normal [[user(normal)]];
};

struct PS_OUTPUT
{
	float4 color [[color(0)]];
	float depth [[depth(any)]];
};

struct VS_INPUT_P
{
	float4 Pos [[attribute(0)]];
};

struct VS_INPUT_PN
{
	float4 Pos [[attribute(0)]];
	float3 Normal [[attribute(1)]];
};

struct VS_INPUT_PT
{
	float4 Pos [[attribute(0)]];
	float3 TexUV [[attribute(2)]];
};

struct VS_INPUT_PNT
{
	float4 Pos [[attribute(0)]];
	float3 Normal [[attribute(1)]];
	float3 TexUV [[attribute(2)]];
};

struct VS_INPUT_PNC
{
	float4 Pos [[attribute(0)]];
	float3 Normal [[attribute(1)]];
	float4 Color [[attribute(3)]];
};

struct VS_INPUT_PTC
{
	float4 Pos [[attribute(0)]];
	float3 TexUV [[attribute(2)]];
	float4 Color [[attribute(3)]];
};

struct VS_INPUT_PTCC
{
	float4 Pos [[attribute(0)]];
	float3 TexUV [[attribute(2)]];
	float4 Color [[attribute(3)]];
	float4 ColorBack [[attribute(4)]];
};

struct VS_INPUT_PNTC
{
	float4 Pos [[attribute(0)]];
	float3 Normal [[attribute(1)]];
	float3 TexUV [[attribute(2)]];
	float4 Color [[attribute(3)]];
};

struct VS_INPUT_PNTCC
{
	float4 Pos [[attribute(0)]];
	float3 Normal [[attribute(1)]];
	float3 TexUV [[attribute(2)]];
	float4 Color [[attribute(3)]];
	float4 ColorBack [[attribute(4)]];
};

// Model -> clip space
static float4 fallbackPosition(float4 pos, float4x4 world, float4x4 view, float4x4 projection)
{
	float4 outPos = pos * world;
	outPos = outPos * view;
	outPos = outPos * projection;

	return outPos;
}

// Rotates (and scales) a normal by the upper 3x3 of the world transform
static float3 fallbackNormal(float3 normal, float4x4 world)
{
	return normal * float3x3(world[0].xyz, world[1].xyz, world[2].xyz);
}

// Layouts without a normal
static VS_OUTPUT fallbackUnlit(float4 pos, float4x4 world, float4x4 view, float4x4 projection)
{
	VS_OUTPUT output;

	output.Pos = fallbackPosition(pos, world, view, projection);
	output.Normal = float3(0.0f, 0.0f, 0.0f);

	return output;
}

// Layouts with a normal
static VS_OUTPUT fallbackLit(float4 pos, float3 normal, float4x4 world, float4x4 view, float4x4 projection)
{
	VS_OUTPUT output;

	output.Pos = fallbackPosition(pos, world, view, projection);
	output.Normal = fallbackNormal(normal, world);

	return output;
}

vertex VS_OUTPUT FallbackVS_P( VS_INPUT_P input [[stage_in]], constant VSConstantBuffer& cb [[buffer(0)]] )
{
	return fallbackUnlit(input.Pos, cb.World, cb.View, cb.Projection);
}

vertex VS_OUTPUT FallbackVS_PT( VS_INPUT_PT input [[stage_in]], constant VSConstantBuffer& cb [[buffer(0)]] )
{
	return fallbackUnlit(input.Pos, cb.World, cb.View, cb.Projection);
}

vertex VS_OUTPUT FallbackVS_PTC( VS_INPUT_PTC input [[stage_in]], constant VSConstantBuffer& cb [[buffer(0)]] )
{
	return fallbackUnlit(input.Pos, cb.World, cb.View, cb.Projection);
}

vertex VS_OUTPUT FallbackVS_PTCC( VS_INPUT_PTCC input [[stage_in]], constant VSConstantBuffer& cb [[buffer(0)]] )
{
	return fallbackUnlit(input.Pos, cb.World, cb.View, cb.Projection);
}

vertex VS_OUTPUT FallbackVS_PN( VS_INPUT_PN input [[stage_in]], constant VSConstantBuffer& cb [[buffer(0)]] )
{
	return fallbackLit(input.Pos, input.Normal, cb.World, cb.View, cb.Projection);
}

vertex VS_OUTPUT FallbackVS_PNT( VS_INPUT_PNT input [[stage_in]], constant VSConstantBuffer& cb [[buffer(0)]] )
{
	return fallbackLit(input.Pos, input.Normal, cb.World, cb.View, cb.Projection);
}

vertex VS_OUTPUT FallbackVS_PNC( VS_INPUT_PNC input [[stage_in]], constant VSConstantBuffer& cb [[buffer(0)]] )
{
	return fallbackLit(input.Pos, input.Normal, cb.World, cb.View, cb.Projection);
}

vertex VS_OUTPUT FallbackVS_PNTC( VS_INPUT_PNTC input [[stage_in]], constant VSConstantBuffer& cb [[buffer(0)]] )
{
	return fallbackLit(input.Pos, input.Normal, cb.World, cb.View, cb.Projection);
}

vertex VS_OUTPUT FallbackVS_PNTCC( VS_INPUT_PNTCC input [[stage_in]], constant VSConstantBuffer& cb [[buffer(0)]] )
{
	return fallbackLit(input.Pos, input.Normal, cb.World, cb.View, cb.Projection);
}


fragment PS_OUTPUT FallbackPS( VS_OUTPUT input [[stage_in]] )
{
	PS_OUTPUT output;

	float4 mainLightDir = float4(-0.5774f, -0.5774f, 0.5774f, 0.0f);

	float pxChkX = fmod(floor(input.Pos.x / 10.0f), 2.0f);
	float pxChkY = fmod(floor(input.Pos.y / 10.0f), 2.0f);

	float3 color = abs(pxChkX-pxChkY) * float3(1.0f, 0.1f, 0.1f);

	float lightInt = 0.7f*dot(-input.Normal, mainLightDir.xyz);
	lightInt = saturate(lightInt) + 0.3f;

	output.color = float4(color * lightInt, 1.0f);
	output.depth = input.Pos.z;

	return output;
}
