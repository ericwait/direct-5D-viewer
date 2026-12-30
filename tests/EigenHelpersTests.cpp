////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#include "TestFramework.h"

#include "D3d/EigenHelpers.h"
#include "D3d/Renderer.h"

#include <cmath>
#include <cstddef>
#include <cstring>

// The transform helpers are column-vector (p' = M * p), right-handed, with
// clip-space depth in [0, 1]. These tests pin those conventions down, along
// with the byte layout the vertex shaders expect from the constant buffer.

namespace
{
	const double tol = 1e-5;

	void checkVec3Near(const Eigen::Vector3f& actual, const Eigen::Vector3f& expected, double tolerance = tol)
	{
		CHECK_NEAR(actual.x(), expected.x(), tolerance);
		CHECK_NEAR(actual.y(), expected.y(), tolerance);
		CHECK_NEAR(actual.z(), expected.z(), tolerance);
	}

	void checkMatrixNear(const Eigen::Matrix4f& actual, const Eigen::Matrix4f& expected, double tolerance = tol)
	{
		for ( int r = 0; r < 4; ++r )
		{
			for ( int c = 0; c < 4; ++c )
				CHECK_NEAR(actual(r,c), expected(r,c), tolerance);
		}
	}

	// A matrix whose 16 entries are all different: entry (r,c) = 10*r + c + 1
	Eigen::Matrix4f distinctMatrix()
	{
		Eigen::Matrix4f m;
		for ( int r = 0; r < 4; ++r )
		{
			for ( int c = 0; c < 4; ++c )
				m(r,c) = 10.0f * r + c + 1.0f;
		}

		return m;
	}
}

TEST_CASE(EigenHelpers, PiConstants)
{
	CHECK_NEAR(kPi, 3.14159265358979323846, 1e-6);
	CHECK_NEAR(kTwoPi, 2.0 * 3.14159265358979323846, 1e-6);
	CHECK_NEAR(std::sin(kPi / 2.0f), 1.0, 1e-6);
}

TEST_CASE(EigenHelpers, RotationsAreCounterClockwiseAboutTheirAxis)
{
	const float quarter = kPi / 2.0f;

	// A quarter turn carries each axis onto the next one (x -> y -> z -> x)
	checkVec3Near(transformNormal(rotationX(quarter), Eigen::Vector3f::UnitY()), Eigen::Vector3f::UnitZ());
	checkVec3Near(transformNormal(rotationY(quarter), Eigen::Vector3f::UnitZ()), Eigen::Vector3f::UnitX());
	checkVec3Near(transformNormal(rotationZ(quarter), Eigen::Vector3f::UnitX()), Eigen::Vector3f::UnitY());

	// The rotation axis itself is untouched
	checkVec3Near(transformNormal(rotationX(0.7f), Eigen::Vector3f::UnitX()), Eigen::Vector3f::UnitX());
	checkVec3Near(transformNormal(rotationY(0.7f), Eigen::Vector3f::UnitY()), Eigen::Vector3f::UnitY());
	checkVec3Near(transformNormal(rotationZ(0.7f), Eigen::Vector3f::UnitZ()), Eigen::Vector3f::UnitZ());

	// Half a turn about Z (the default root rotation) flips x and y
	checkVec3Near(transformPoint(rotationZ(kPi), Eigen::Vector3f(1.0f, 2.0f, 3.0f)), Eigen::Vector3f(-1.0f, -2.0f, 3.0f));
}

TEST_CASE(EigenHelpers, RotationsMatchTheStandardColumnVectorMatrices)
{
	const float angle = 0.6f;
	const float c = std::cos(angle);
	const float s = std::sin(angle);

	Eigen::Matrix4f expectedX;
	expectedX <<
		1.0f, 0.0f, 0.0f, 0.0f,
		0.0f,    c,   -s, 0.0f,
		0.0f,    s,    c, 0.0f,
		0.0f, 0.0f, 0.0f, 1.0f;

	Eigen::Matrix4f expectedY;
	expectedY <<
		   c, 0.0f,    s, 0.0f,
		0.0f, 1.0f, 0.0f, 0.0f,
		  -s, 0.0f,    c, 0.0f,
		0.0f, 0.0f, 0.0f, 1.0f;

	Eigen::Matrix4f expectedZ;
	expectedZ <<
		   c,   -s, 0.0f, 0.0f,
		   s,    c, 0.0f, 0.0f,
		0.0f, 0.0f, 1.0f, 0.0f,
		0.0f, 0.0f, 0.0f, 1.0f;

	checkMatrixNear(rotationX(angle), expectedX);
	checkMatrixNear(rotationY(angle), expectedY);
	checkMatrixNear(rotationZ(angle), expectedZ);

	// Opposite angles undo each other
	checkMatrixNear(rotationY(angle) * rotationY(-angle), Eigen::Matrix4f::Identity());

	// RotationTransform about a coordinate axis is the same rotation
	checkMatrixNear(RotationTransform(angle, Eigen::Vector3f::UnitY()).matrix(), rotationY(angle));
}

TEST_CASE(EigenHelpers, TranslationAndScalingComposeRightToLeft)
{
	const Eigen::Vector3f point(1.0f, 2.0f, 3.0f);

	checkVec3Near(transformPoint(translation(10.0f, 20.0f, 30.0f), point), Eigen::Vector3f(11.0f, 22.0f, 33.0f));
	checkVec3Near(transformPoint(scaling(2.0f, 3.0f, 4.0f), point), Eigen::Vector3f(2.0f, 6.0f, 12.0f));

	// The right-most transform is applied first
	const Eigen::Matrix4f scaleThenMove = translation(10.0f, 20.0f, 30.0f) * scaling(2.0f, 3.0f, 4.0f);
	const Eigen::Matrix4f moveThenScale = scaling(2.0f, 3.0f, 4.0f) * translation(10.0f, 20.0f, 30.0f);
	checkVec3Near(transformPoint(scaleThenMove, point), Eigen::Vector3f(12.0f, 26.0f, 42.0f));
	checkVec3Near(transformPoint(moveThenScale, point), Eigen::Vector3f(22.0f, 66.0f, 132.0f));

	// The translation lives in the last column
	const Eigen::Matrix4f move = translation(10.0f, 20.0f, 30.0f);
	CHECK_EQ(move(0,3), 10.0f);
	CHECK_EQ(move(1,3), 20.0f);
	CHECK_EQ(move(2,3), 30.0f);
	CHECK_EQ(move(3,3), 1.0f);
	CHECK_EQ(move(3,0), 0.0f);
}

TEST_CASE(EigenHelpers, TransformPointDividesByWAndTransformNormalIgnoresTranslation)
{
	const Eigen::Matrix4f move = translation(5.0f, 6.0f, 7.0f);
	const Eigen::Vector3f v(1.0f, 2.0f, 3.0f);

	checkVec3Near(transformPoint(move, v), Eigen::Vector3f(6.0f, 8.0f, 10.0f));
	checkVec3Near(transformNormal(move, v), v);

	// Directions still pick up rotation and scale
	const Eigen::Matrix4f m = move * rotationZ(kPi / 2.0f) * scaling(2.0f, 2.0f, 2.0f);
	checkVec3Near(transformNormal(m, Eigen::Vector3f::UnitX()), Eigen::Vector3f(0.0f, 2.0f, 0.0f));
	checkVec3Near(transformPoint(m, Eigen::Vector3f::UnitX()), Eigen::Vector3f(5.0f, 8.0f, 7.0f));

	// Homogeneous divide: a bottom row of (0, 0, 0, 2) halves the result
	Eigen::Matrix4f halve = Eigen::Matrix4f::Identity();
	halve(3,3) = 2.0f;
	checkVec3Near(transformPoint(halve, v), Eigen::Vector3f(0.5f, 1.0f, 1.5f));
	checkVec3Near(transformNormal(halve, v), v);
}

TEST_CASE(EigenHelpers, LookAtRHPutsTheEyeAtTheOriginLookingDownNegativeZ)
{
	const Eigen::Vector3f eye(0.0f, 0.0f, 10.0f);
	const Eigen::Vector3f focus(0.0f, 0.0f, 0.0f);
	const Eigen::Vector3f up(0.0f, 1.0f, 0.0f);

	const Eigen::Matrix4f view = lookAtRH(eye, focus, up);

	checkVec3Near(transformPoint(view, eye), Eigen::Vector3f::Zero());
	checkVec3Near(transformPoint(view, focus), Eigen::Vector3f(0.0f, 0.0f, -10.0f));
	// World +X stays to the right and world +Y stays up for this view
	checkVec3Near(transformPoint(view, Eigen::Vector3f(1.0f, 2.0f, 0.0f)), Eigen::Vector3f(1.0f, 2.0f, -10.0f));

	// Rows are [s, -s.eye], [u, -u.eye], [-f, f.eye], [0, 0, 0, 1]
	Eigen::Matrix4f expected;
	expected <<
		1.0f, 0.0f, 0.0f,   0.0f,
		0.0f, 1.0f, 0.0f,   0.0f,
		0.0f, 0.0f, 1.0f, -10.0f,
		0.0f, 0.0f, 0.0f,   1.0f;
	checkMatrixNear(view, expected);
}

TEST_CASE(EigenHelpers, LookAtRHObliqueViewIsARigidRightHandedTransform)
{
	const Eigen::Vector3f eye(3.0f, 4.0f, 5.0f);
	const Eigen::Vector3f focus(-1.0f, 0.5f, 2.0f);
	const Eigen::Vector3f up(0.0f, 1.0f, 0.0f);

	const Eigen::Matrix4f view = lookAtRH(eye, focus, up);
	const float distance = (focus - eye).norm();

	checkVec3Near(transformPoint(view, eye), Eigen::Vector3f::Zero());
	checkVec3Near(transformPoint(view, focus), Eigen::Vector3f(0.0f, 0.0f, -distance));

	// Orthonormal rotation with determinant +1 (no mirroring)
	const Eigen::Matrix3f rotation = view.topLeftCorner<3,3>();
	const Eigen::Matrix3f shouldBeIdentity = rotation * rotation.transpose();
	for ( int r = 0; r < 3; ++r )
	{
		for ( int c = 0; c < 3; ++c )
			CHECK_NEAR(shouldBeIdentity(r,c), (r == c) ? 1.0 : 0.0, tol);
	}
	CHECK_NEAR(rotation.determinant(), 1.0, tol);

	// The up hint ends up in the upper half of the view
	CHECK(transformNormal(view, up).y() > 0.0f);

	// Bottom row is untouched
	CHECK_EQ(view(3,0), 0.0f);
	CHECK_EQ(view(3,1), 0.0f);
	CHECK_EQ(view(3,2), 0.0f);
	CHECK_EQ(view(3,3), 1.0f);
}

TEST_CASE(EigenHelpers, PerspectiveMapsNearToZeroAndFarToOne)
{
	const float fovY = kPi / 4.0f;
	const float aspect = 800.0f / 600.0f;
	const float nearZ = 0.1f;
	const float farZ = 25.0f;

	const Eigen::Matrix4f proj = perspectiveFovRH_ZO(fovY, aspect, nearZ, farZ);

	// Right-handed: visible points have negative view-space z
	CHECK_NEAR(transformPoint(proj, Eigen::Vector3f(0.0f, 0.0f, -nearZ)).z(), 0.0, tol);
	CHECK_NEAR(transformPoint(proj, Eigen::Vector3f(0.0f, 0.0f, -farZ)).z(), 1.0, 1e-4);

	// Depth increases monotonically in between
	const float midDepth = transformPoint(proj, Eigen::Vector3f(0.0f, 0.0f, -5.0f)).z();
	CHECK(midDepth > 0.0f);
	CHECK(midDepth < 1.0f);

	// w carries the distance in front of the eye
	const Eigen::Vector4f clip = proj * Eigen::Vector4f(1.0f, 2.0f, -5.0f, 1.0f);
	CHECK_NEAR(clip.w(), 5.0, tol);

	// The frustum's top-right edge lands on the clip-space corner (+1, +1)
	const float depth = 7.0f;
	const float halfHeight = std::tan(fovY * 0.5f) * depth;
	const Eigen::Vector3f corner = transformPoint(proj, Eigen::Vector3f(halfHeight * aspect, halfHeight, -depth));
	CHECK_NEAR(corner.x(), 1.0, tol);
	CHECK_NEAR(corner.y(), 1.0, tol);

	// Exact entries
	const float yScale = 1.0f / std::tan(fovY * 0.5f);
	Eigen::Matrix4f expected = Eigen::Matrix4f::Zero();
	expected(0,0) = yScale / aspect;
	expected(1,1) = yScale;
	expected(2,2) = farZ / (nearZ - farZ);
	expected(2,3) = (nearZ * farZ) / (nearZ - farZ);
	expected(3,2) = -1.0f;
	checkMatrixNear(proj, expected, 0.0);
}

TEST_CASE(EigenHelpers, OrthographicMapsTheViewBoxToClipSpace)
{
	const float width = 8.0f;
	const float height = 2.0f;
	const float nearZ = 0.01f;
	const float farZ = 100.0f;

	const Eigen::Matrix4f proj = orthographicRH_ZO(width, height, nearZ, farZ);

	checkVec3Near(transformPoint(proj, Eigen::Vector3f(width / 2.0f, height / 2.0f, -nearZ)), Eigen::Vector3f(1.0f, 1.0f, 0.0f));
	checkVec3Near(transformPoint(proj, Eigen::Vector3f(-width / 2.0f, -height / 2.0f, -farZ)), Eigen::Vector3f(-1.0f, -1.0f, 1.0f));

	// No perspective: w stays 1 and x/y do not depend on depth
	const Eigen::Vector4f clipNear = proj * Eigen::Vector4f(1.0f, 0.5f, -1.0f, 1.0f);
	const Eigen::Vector4f clipFar = proj * Eigen::Vector4f(1.0f, 0.5f, -50.0f, 1.0f);
	CHECK_EQ(clipNear.w(), 1.0f);
	CHECK_EQ(clipFar.w(), 1.0f);
	CHECK_EQ(clipNear.x(), clipFar.x());
	CHECK_EQ(clipNear.y(), clipFar.y());
	CHECK(clipFar.z() > clipNear.z());

	// Exact entries
	Eigen::Matrix4f expected = Eigen::Matrix4f::Zero();
	expected(0,0) = 2.0f / width;
	expected(1,1) = 2.0f / height;
	expected(2,2) = 1.0f / (nearZ - farZ);
	expected(2,3) = nearZ / (nearZ - farZ);
	expected(3,3) = 1.0f;
	checkMatrixNear(proj, expected, 0.0);
}

TEST_CASE(EigenHelpers, ProjectPointMapsWorldToViewportPixels)
{
	const float vpW = 800.0f;
	const float vpH = 600.0f;
	const float fovY = kPi / 4.0f;
	const float nearZ = 0.1f;
	const float farZ = 25.0f;
	const float eyeDist = 10.0f;
	const double pixTol = 1e-2;

	const Eigen::Matrix4f proj = perspectiveFovRH_ZO(fovY, vpW / vpH, nearZ, farZ);
	const Eigen::Matrix4f view = lookAtRH(Eigen::Vector3f(0.0f, 0.0f, eyeDist), Eigen::Vector3f::Zero(), Eigen::Vector3f::UnitY());
	const Eigen::Matrix4f identity = Eigen::Matrix4f::Identity();

	// The look-at point projects to the middle of the viewport
	const Eigen::Vector3f center = projectPoint(Eigen::Vector3f::Zero(), 0.0f, 0.0f, vpW, vpH, 0.0f, 1.0f, proj, view, identity);
	CHECK_NEAR(center.x(), vpW / 2.0, pixTol);
	CHECK_NEAR(center.y(), vpH / 2.0, pixTol);
	CHECK(center.z() > 0.0f);
	CHECK(center.z() < 1.0f);

	// Pixel y grows downward: the top of the frustum is row 0, the bottom is row vpH
	const float halfHeight = std::tan(fovY * 0.5f) * eyeDist;
	const float halfWidth = halfHeight * (vpW / vpH);
	const Eigen::Vector3f topRight = projectPoint(Eigen::Vector3f(halfWidth, halfHeight, 0.0f), 0.0f, 0.0f, vpW, vpH, 0.0f, 1.0f, proj, view, identity);
	const Eigen::Vector3f bottomLeft = projectPoint(Eigen::Vector3f(-halfWidth, -halfHeight, 0.0f), 0.0f, 0.0f, vpW, vpH, 0.0f, 1.0f, proj, view, identity);
	CHECK_NEAR(topRight.x(), vpW, pixTol);
	CHECK_NEAR(topRight.y(), 0.0, pixTol);
	CHECK_NEAR(bottomLeft.x(), 0.0, pixTol);
	CHECK_NEAR(bottomLeft.y(), vpH, pixTol);

	// The world transform is applied first
	const Eigen::Vector3f moved = projectPoint(Eigen::Vector3f::Zero(), 0.0f, 0.0f, vpW, vpH, 0.0f, 1.0f, proj, view, translation(halfWidth, halfHeight, 0.0f));
	checkVec3Near(moved, topRight, pixTol);

	// Viewport offset and depth range
	const Eigen::Vector3f offset = projectPoint(Eigen::Vector3f::Zero(), 100.0f, 50.0f, vpW, vpH, 0.25f, 0.75f, proj, view, identity);
	CHECK_NEAR(offset.x(), 100.0 + vpW / 2.0, pixTol);
	CHECK_NEAR(offset.y(), 50.0 + vpH / 2.0, pixTol);
	CHECK_NEAR(offset.z(), 0.25 + 0.5 * center.z(), tol);

	// Depth endpoints
	const Eigen::Vector3f nearPt = projectPoint(Eigen::Vector3f(0.0f, 0.0f, eyeDist - nearZ), 0.0f, 0.0f, vpW, vpH, 0.0f, 1.0f, proj, view, identity);
	const Eigen::Vector3f farPt = projectPoint(Eigen::Vector3f(0.0f, 0.0f, eyeDist - farZ), 0.0f, 0.0f, vpW, vpH, 0.0f, 1.0f, proj, view, identity);
	CHECK_NEAR(nearPt.z(), 0.0, 1e-4);
	CHECK_NEAR(farPt.z(), 1.0, 1e-4);
}

TEST_CASE(EigenHelpers, VertexConstBufferTransposeMatchesHlslRowVectorMul)
{
	using ConstBuffer = Renderer::VertexShaderConstBuffer;

	// cbuffer VSConstantBuffer { matrix World; matrix View; matrix Projection; float4 planes; }
	CHECK_EQ(sizeof(ConstBuffer), size_t(208));
	CHECK_EQ(offsetof(ConstBuffer, worldTransform), size_t(0));
	CHECK_EQ(offsetof(ConstBuffer, viewTransform), size_t(64));
	CHECK_EQ(offsetof(ConstBuffer, projectionTransform), size_t(128));
	CHECK_EQ(offsetof(ConstBuffer, depthPeelPlanes), size_t(192));

	// A column-vector transform with 16 distinct entries, uploaded as the renderer does
	const Eigen::Matrix4f world = distinctMatrix();

	ConstBuffer vcb;
	vcb.worldTransform = world.transpose();
	vcb.viewTransform = Eigen::Matrix4f::Identity();
	vcb.projectionTransform = Eigen::Matrix4f::Identity();
	vcb.depthPeelPlanes = Eigen::Vector4f(0.25f, 0.75f, 0.0f, 0.0f);

	float raw[52];
	REQUIRE(sizeof(raw) == sizeof(vcb));
	std::memcpy(raw, &vcb, sizeof(raw));

	// The buffer holds the column-vector matrix in row-major order: float [4*r + c] is M(r,c)
	for ( int r = 0; r < 4; ++r )
	{
		for ( int c = 0; c < 4; ++c )
			CHECK_EQ(raw[4 * r + c], world(r,c));
	}

	// HLSL packs "matrix World" column-major, so its column j is raw[4*j .. 4*j+3],
	// and mul(Pos, World) (row vector on the left) yields out[j] = dot(Pos, column j).
	// That must be the column-vector product World * Pos.
	const Eigen::Vector4f pos(0.5f, -2.0f, 3.0f, 1.0f);
	const Eigen::Vector4f expected = world * pos;
	for ( int j = 0; j < 4; ++j )
	{
		float out = 0.0f;
		for ( int i = 0; i < 4; ++i )
			out += pos(i) * raw[4 * j + i];

		CHECK_NEAR(out, expected(j), tol);
	}

	// The translation of a column-vector transform lands in floats 3, 7 and 11
	vcb.worldTransform = translation(7.0f, 8.0f, 9.0f).transpose();
	std::memcpy(raw, &vcb, sizeof(raw));
	CHECK_EQ(raw[3], 7.0f);
	CHECK_EQ(raw[7], 8.0f);
	CHECK_EQ(raw[11], 9.0f);
	CHECK_EQ(raw[12], 0.0f);
	CHECK_EQ(raw[15], 1.0f);

	// The peel planes follow the three matrices
	CHECK_EQ(raw[48], 0.25f);
	CHECK_EQ(raw[49], 0.75f);
}
