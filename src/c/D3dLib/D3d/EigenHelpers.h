////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

// Portable transform helpers: Eigen and <cmath> only (no Windows or DirectX
// headers), so everything here can be used and tested headlessly.
//
// Conventions
//   - Column vectors: a point is transformed as p' = M * p, and transforms
//     compose right-to-left (C = B * A applies A first, then B).
//   - Right-handed view space looking down -Z.
//   - Clip-space depth in [0, 1] (Direct3D), hence the "_ZO" (zero-to-one) suffix.
//
// HLSL constant buffers in this project use mul(rowVector, matrix), so a
// column-vector matrix M must be uploaded as M.transpose() (see
// Renderer::VertexShaderConstBuffer).

#pragma once

#include <Eigen/Core>
#include <Eigen/Geometry>

#include <cmath>

inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kTwoPi = 2.0f * kPi;

// Some convenience functions for making useful transform types out of geometry types
inline Eigen::Affine3f RotationTransform(float angle, const Eigen::Vector3f& axis)
{
	return Eigen::Affine3f(Eigen::AngleAxisf(angle, axis));
}

// Counter-clockwise rotations (looking down the axis toward the origin), angle in radians
inline Eigen::Matrix4f rotationX(float angle)
{
	return Eigen::Affine3f(Eigen::AngleAxisf(angle, Eigen::Vector3f::UnitX())).matrix();
}

inline Eigen::Matrix4f rotationY(float angle)
{
	return Eigen::Affine3f(Eigen::AngleAxisf(angle, Eigen::Vector3f::UnitY())).matrix();
}

inline Eigen::Matrix4f rotationZ(float angle)
{
	return Eigen::Affine3f(Eigen::AngleAxisf(angle, Eigen::Vector3f::UnitZ())).matrix();
}

inline Eigen::Matrix4f translation(float x, float y, float z)
{
	Eigen::Matrix4f m = Eigen::Matrix4f::Identity();
	m(0,3) = x;
	m(1,3) = y;
	m(2,3) = z;

	return m;
}

inline Eigen::Matrix4f scaling(float sx, float sy, float sz)
{
	Eigen::Matrix4f m = Eigen::Matrix4f::Identity();
	m(0,0) = sx;
	m(1,1) = sy;
	m(2,2) = sz;

	return m;
}

// Right-handed view matrix: the eye sits at the origin looking down -Z
inline Eigen::Matrix4f lookAtRH(const Eigen::Vector3f& eye, const Eigen::Vector3f& focus, const Eigen::Vector3f& up)
{
	const Eigen::Vector3f f = (focus - eye).normalized();
	const Eigen::Vector3f s = f.cross(up).normalized();
	const Eigen::Vector3f u = s.cross(f);

	Eigen::Matrix4f m;
	m <<
		 s.x(),  s.y(),  s.z(), -s.dot(eye),
		 u.x(),  u.y(),  u.z(), -u.dot(eye),
		-f.x(), -f.y(), -f.z(),  f.dot(eye),
		 0.0f,   0.0f,   0.0f,   1.0f;

	return m;
}

// Right-handed perspective projection; view-space z = -nearZ maps to depth 0 and z = -farZ to depth 1
inline Eigen::Matrix4f perspectiveFovRH_ZO(float fovY, float aspect, float nearZ, float farZ)
{
	const float yScale = 1.0f / std::tan(fovY * 0.5f);
	const float xScale = yScale / aspect;
	const float zRange = nearZ - farZ;

	Eigen::Matrix4f m = Eigen::Matrix4f::Zero();
	m(0,0) = xScale;
	m(1,1) = yScale;
	m(2,2) = farZ / zRange;
	m(2,3) = (nearZ * farZ) / zRange;
	m(3,2) = -1.0f;

	return m;
}

// Right-handed orthographic projection centered on the view axis; depth in [0, 1]
inline Eigen::Matrix4f orthographicRH_ZO(float width, float height, float nearZ, float farZ)
{
	const float zRange = nearZ - farZ;

	Eigen::Matrix4f m = Eigen::Matrix4f::Zero();
	m(0,0) = 2.0f / width;
	m(1,1) = 2.0f / height;
	m(2,2) = 1.0f / zRange;
	m(2,3) = nearZ / zRange;
	m(3,3) = 1.0f;

	return m;
}

// Transforms a position (w = 1) and applies the homogeneous divide
inline Eigen::Vector3f transformPoint(const Eigen::Matrix4f& m, const Eigen::Vector3f& p)
{
	const Eigen::Vector4f h = m * Eigen::Vector4f(p.x(), p.y(), p.z(), 1.0f);

	return h.head<3>() / h.w();
}

// Transforms a direction (w = 0): rotation/scale only, no translation
inline Eigen::Vector3f transformNormal(const Eigen::Matrix4f& m, const Eigen::Vector3f& v)
{
	return m.topLeftCorner<3,3>() * v;
}

// Projects a point through world, view and projection into viewport (pixel)
// coordinates: x grows right, y grows down, z is depth remapped to [minZ, maxZ].
inline Eigen::Vector3f projectPoint(const Eigen::Vector3f& worldPt, float vpX, float vpY, float vpW, float vpH,
	float minZ, float maxZ, const Eigen::Matrix4f& proj, const Eigen::Matrix4f& view, const Eigen::Matrix4f& world)
{
	const Eigen::Matrix4f worldViewProj = proj * view * world;
	const Eigen::Vector3f ndc = transformPoint(worldViewProj, worldPt);

	return Eigen::Vector3f(
		vpX + (ndc.x() + 1.0f) * 0.5f * vpW,
		vpY + (1.0f - ndc.y()) * 0.5f * vpH,
		minZ + ndc.z() * (maxZ - minZ));
}
