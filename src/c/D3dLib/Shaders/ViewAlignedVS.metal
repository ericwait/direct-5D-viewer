////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

// Metal port of ViewAlignedVS.hlsl: the vertex shader of the view-aligned
// slices that the volume is drawn on. Outputs must stay in step with the
// PS_INPUT of ViewAlignedVolumePS.metal.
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

struct VS_INPUT_PT
{
	float4 Pos [[attribute(0)]];
	float3 TextureUV [[attribute(2)]];
};

// The HLSL version declares float4 clipPlane[2] : SV_ClipDistance, which is
// eight clip distances; they are listed here in the same order.
//
// Normal is not used by the volume shader itself; it is there (as zero) so the
// fallback pixel shader can still be linked against this vertex shader.
struct VS_OUTPUT
{
	float4 Pos [[position]];
	float3 TextureUV [[user(texcoord0)]];
	float3 Dpth [[user(texcoord1)]];
	float3 Normal [[user(normal)]];
	float clipPlane [[clip_distance]] [8];
};

vertex VS_OUTPUT ViewAlignedVS_PT( VS_INPUT_PT input [[stage_in]], constant VSConstantBuffer& cb [[buffer(0)]] )
{
	VS_OUTPUT output;

	// World carries the slice's view-aligned position into volume texture space
	output.TextureUV = (float4(input.TextureUV, 1.0f) * cb.World).xyz;

	// Clip to the unit texture cube and to the front and back peel planes
	output.clipPlane[0] = output.TextureUV.x;
	output.clipPlane[1] = output.TextureUV.y;
	output.clipPlane[2] = output.TextureUV.z;
	output.clipPlane[3] = input.Pos.z-cb.depthPeelPlanes.x;
	output.clipPlane[4] = 1.0f-output.TextureUV.x;
	output.clipPlane[5] = 1.0f-output.TextureUV.y;
	output.clipPlane[6] = 1.0f-output.TextureUV.z;
	output.clipPlane[7] = cb.depthPeelPlanes.y-input.Pos.z;

	output.Pos = input.Pos * cb.View;
	output.Pos = output.Pos * cb.Projection;
	output.Dpth = input.Pos.xyz;
	output.Normal = float3(0.0f, 0.0f, 0.0f);

	return output;
}
