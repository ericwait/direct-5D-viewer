////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#include "TestFramework.h"

#include "D3d/Camera.h"
#include "D3d/EigenHelpers.h"

#include <cmath>

// Cameras are pure math (Eigen): no device, window, or viewer context is
// involved. All transforms are column-vector matrices (p' = M * p).

namespace
{
	const double tol = 1e-4;

	const Vec<float> eyePos(0.0f, 0.0f, 10.0f);
	const Vec<float> origin(0.0f, 0.0f, 0.0f);
	const Vec<float> upDir(0.0f, 1.0f, 0.0f);
	// Only x (width) and y (height) are used by the cameras
	const Vec<int> viewport(800, 600, 1);

	// Matches Camera::fovY
	const double fovY = kPi / 4.0;

	void checkFiniteNonZero(const Eigen::Matrix4f& matrix)
	{
		bool allFinite = true;
		bool anyNonZero = false;
		for ( int r = 0; r < 4; ++r )
		{
			for ( int c = 0; c < 4; ++c )
			{
				allFinite = allFinite && std::isfinite(matrix(r,c));
				anyNonZero = anyNonZero || (matrix(r,c) != 0.0f);
			}
		}

		CHECK(allFinite);
		CHECK(anyNonZero);

		// A usable transform must also be invertible. Computed in double precision:
		// pixel-scale transforms have tiny (but perfectly valid) determinants.
		const double det = matrix.cast<double>().determinant();
		CHECK(std::isfinite(det));
		CHECK(det != 0.0);
	}

	void checkVecNear(const Vec<float>& actual, const Vec<float>& expected, double tolerance = tol)
	{
		CHECK_NEAR(actual.x, expected.x, tolerance);
		CHECK_NEAR(actual.y, expected.y, tolerance);
		CHECK_NEAR(actual.z, expected.z, tolerance);
	}

	// World-space point -> view space using the camera's view transform
	Vec<float> toViewSpace(const Camera& camera, const Vec<float>& worldPoint)
	{
		const Eigen::Vector3f result = transformPoint(camera.getViewTransform(), Eigen::Vector3f(worldPoint.x, worldPoint.y, worldPoint.z));

		return Vec<float>(result.x(), result.y(), result.z());
	}

	Vec<float> normalized(Vec<float> v)
	{
		return Vec<float>(v.normal());
	}

	// The ray through the middle of the viewport must leave the eye along the view direction
	void checkCenterRay(Camera& camera, const Vec<float>& expectedOrigin, const Vec<float>& expectedDir)
	{
		Vec<float> rayOrigin;
		Vec<float> rayDir;
		camera.getRay(viewport.x / 2, viewport.y / 2, rayOrigin, rayDir);

		checkVecNear(rayOrigin, expectedOrigin);
		checkVecNear(normalized(rayDir), normalized(expectedDir));
	}
}

TEST_CASE(Camera, PerspectiveMatricesAreFiniteAndNonZero)
{
	Camera camera(eyePos, origin, upDir, viewport);

	checkFiniteNonZero(camera.getViewTransform());
	checkFiniteNonZero(camera.getProjectionTransform());

	// Right-handed look-at: the look position sits straight ahead on -Z at the eye distance
	checkVecNear(toViewSpace(camera, origin), Vec<float>(0.0f, 0.0f, -10.0f));
	checkVecNear(toViewSpace(camera, eyePos), Vec<float>(0.0f, 0.0f, 0.0f));
	checkVecNear(toViewSpace(camera, Vec<float>(1.0f, 2.0f, 0.0f)), Vec<float>(1.0f, 2.0f, -10.0f));
}

TEST_CASE(Camera, OrthoMatricesAreFiniteAndNonZero)
{
	OrthoCamera camera(eyePos, origin, upDir, viewport);

	checkFiniteNonZero(camera.getViewTransform());
	checkFiniteNonZero(camera.getProjectionTransform());

	// Orthographic: no perspective divide, so w stays 1 for any depth
	// (the bottom row of a column-vector projection produces w)
	const Eigen::Matrix4f& proj = camera.getProjectionTransform();
	CHECK_EQ(proj(3,0), 0.0f);
	CHECK_EQ(proj(3,1), 0.0f);
	CHECK_EQ(proj(3,2), 0.0f);
	CHECK_EQ(proj(3,3), 1.0f);
}

TEST_CASE(Camera, TextMatricesAreFiniteAndNonZero)
{
	TextCamera camera(eyePos, origin, upDir, viewport);

	checkFiniteNonZero(camera.getViewTransform());
	checkFiniteNonZero(camera.getProjectionTransform());

	// The text view maps pixel coordinates onto the near plane: the viewport's
	// top-left and bottom-right pixels land on opposite clip-space corners.
	const Eigen::Matrix4f viewProj = camera.getProjectionTransform() * camera.getViewTransform();

	const Eigen::Vector3f topLeft(0.0f, 0.0f, 0.0f);
	const Eigen::Vector3f bottomRight(static_cast<float>(viewport.x), static_cast<float>(viewport.y), 0.0f);
	const Eigen::Vector3f clipTopLeft = transformPoint(viewProj, topLeft);
	const Eigen::Vector3f clipBottomRight = transformPoint(viewProj, bottomRight);

	CHECK_NEAR(clipTopLeft.x(), -1.0, tol);
	CHECK_NEAR(clipTopLeft.y(), 1.0, tol);
	CHECK_NEAR(clipBottomRight.x(), 1.0, tol);
	CHECK_NEAR(clipBottomRight.y(), -1.0, tol);
}

TEST_CASE(Camera, MoveTranslatesViewAndResetRestoresIt)
{
	Camera camera(eyePos, origin, upDir, viewport);
	const Vec<float> delta(1.5f, -2.0f, 3.0f);
	const Vec<float> probe(0.25f, 0.5f, -1.0f);

	const Vec<float> probeBefore = toViewSpace(camera, probe);

	camera.move(delta);

	// Eye and look position move together: orientation is unchanged...
	checkCenterRay(camera, eyePos + delta, origin - eyePos);
	// ...and the world appears shifted by exactly -delta
	checkVecNear(toViewSpace(camera, probe + delta), probeBefore);
	checkVecNear(toViewSpace(camera, eyePos + delta), Vec<float>(0.0f, 0.0f, 0.0f));
	checkFiniteNonZero(camera.getViewTransform());

	// Moves accumulate
	camera.move(delta);
	checkCenterRay(camera, eyePos + delta * 2.0f, origin - eyePos);

	camera.resetCamera();

	checkCenterRay(camera, eyePos, origin - eyePos);
	checkVecNear(toViewSpace(camera, probe), probeBefore);
}

TEST_CASE(Camera, ResetRestoresOrientationAndNearPlane)
{
	Camera camera(eyePos, origin, upDir, viewport);

	const Eigen::Matrix4f defaultProj = camera.getProjectionTransform();
	const float defaultNearZ = camera.getNearZ();
	CHECK(defaultNearZ > 0.0f);

	// Disturb everything resetCamera() is responsible for
	camera.setCamera(Vec<float>(5.0f, 5.0f, 5.0f), Vec<float>(1.0f, 0.0f, 0.0f), Vec<float>(0.0f, 0.0f, 1.0f));
	camera.setNearZ(2.0f);
	CHECK_EQ(camera.getNearZ(), 2.0f);

	const Eigen::Matrix4f changedProj = camera.getProjectionTransform();
	CHECK(changedProj(2,2) != defaultProj(2,2));

	camera.resetCamera();

	CHECK_EQ(camera.getNearZ(), defaultNearZ);
	checkCenterRay(camera, eyePos, origin - eyePos);

	const Eigen::Matrix4f resetProj = camera.getProjectionTransform();
	for ( int r = 0; r < 4; ++r )
	{
		for ( int c = 0; c < 4; ++c )
			CHECK_EQ(resetProj(r,c), defaultProj(r,c));
	}
}

TEST_CASE(Camera, SetNearZClampsToPositiveValue)
{
	// Regression: setNearZ used to clamp to 0, which yields a singular
	// perspective projection (a perspective projection needs nearZ > 0).
	Camera camera(eyePos, origin, upDir, viewport);

	camera.setNearZ(0.0f);
	CHECK(camera.getNearZ() > 0.0f);
	checkFiniteNonZero(camera.getProjectionTransform());
	const float clampedNearZ = camera.getNearZ();

	camera.setNearZ(-5.0f);
	CHECK(camera.getNearZ() > 0.0f);
	CHECK_EQ(camera.getNearZ(), clampedNearZ);
	checkFiniteNonZero(camera.getProjectionTransform());

	// The clamp must stay well below any near plane a caller would really ask for
	CHECK(clampedNearZ < 0.01f);

	// Ordinary positive values pass through untouched
	camera.setNearZ(0.5f);
	CHECK_EQ(camera.getNearZ(), 0.5f);
	checkFiniteNonZero(camera.getProjectionTransform());

	camera.setNearZ(2.0f);
	CHECK_EQ(camera.getNearZ(), 2.0f);
	checkFiniteNonZero(camera.getProjectionTransform());
}

TEST_CASE(Camera, CenterRayPointsAlongViewDirection)
{
	// Looking down -Z
	Camera front(eyePos, origin, upDir, viewport);
	checkCenterRay(front, eyePos, Vec<float>(0.0f, 0.0f, -1.0f));

	// Looking down +X from the side
	const Vec<float> sideEye(-4.0f, 0.0f, 0.0f);
	Camera side(sideEye, origin, upDir, viewport);
	checkCenterRay(side, sideEye, Vec<float>(1.0f, 0.0f, 0.0f));

	// Arbitrary oblique view with an off-origin target
	const Vec<float> obliqueEye(3.0f, 4.0f, 5.0f);
	const Vec<float> obliqueLook(-1.0f, 0.5f, 2.0f);
	Camera oblique(obliqueEye, obliqueLook, upDir, viewport);
	checkCenterRay(oblique, obliqueEye, obliqueLook - obliqueEye);

	// The other camera types share the same picking code
	OrthoCamera ortho(eyePos, origin, upDir, viewport);
	checkCenterRay(ortho, eyePos, Vec<float>(0.0f, 0.0f, -1.0f));
}

TEST_CASE(Camera, OffCenterRaysFanOutFromTheEye)
{
	Camera camera(eyePos, origin, upDir, viewport);

	Vec<float> rayOrigin;
	Vec<float> left, right, top, bottom;
	camera.getRay(0, viewport.y / 2, rayOrigin, left);
	checkVecNear(rayOrigin, eyePos);
	camera.getRay(viewport.x, viewport.y / 2, rayOrigin, right);
	camera.getRay(viewport.x / 2, 0, rayOrigin, top);
	camera.getRay(viewport.x / 2, viewport.y, rayOrigin, bottom);

	// Screen X grows to the right, screen Y grows downward
	CHECK(left.x < 0.0f);
	CHECK(right.x > 0.0f);
	CHECK(top.y > 0.0f);
	CHECK(bottom.y < 0.0f);

	// Symmetric about the view axis
	CHECK_NEAR(left.x, -right.x, tol);
	CHECK_NEAR(top.y, -bottom.y, tol);
	CHECK_NEAR(left.y, 0.0, tol);
	CHECK_NEAR(top.x, 0.0, tol);

	// The top edge sits at half the vertical field of view, the side edges at
	// that scaled by the aspect ratio
	const double halfHeight = std::tan(fovY / 2.0);
	const double aspect = static_cast<double>(viewport.x) / viewport.y;
	CHECK_NEAR(top.y / -top.z, halfHeight, tol);
	CHECK_NEAR(right.x / -right.z, halfHeight * aspect, tol);
}

TEST_CASE(Camera, VolUnitsPerPixIsPositiveAndScalesWithDistance)
{
	Camera camera(eyePos, origin, upDir, viewport);

	const float unitsPerPix = camera.getVolUnitsPerPix();
	CHECK(std::isfinite(unitsPerPix));
	CHECK(unitsPerPix > 0.0f);

	// One pixel at the volume origin spans (visible height at that depth) / (viewport height)
	const double expected = 2.0 * 10.0 * std::tan(fovY / 2.0) / viewport.y;
	CHECK_NEAR(unitsPerPix, expected, expected * 0.01);

	// Twice as far away -> each pixel covers twice as much of the volume
	camera.move(Vec<float>(0.0f, 0.0f, 10.0f));
	const float farUnitsPerPix = camera.getVolUnitsPerPix();
	CHECK(farUnitsPerPix > unitsPerPix);
	CHECK_NEAR(farUnitsPerPix, 2.0 * expected, expected * 0.02);

	camera.resetCamera();
	CHECK_NEAR(camera.getVolUnitsPerPix(), unitsPerPix, expected * 1e-3);

	// Twice the resolution -> each pixel covers half as much
	camera.setViewportSize(Vec<int>(viewport.x * 2, viewport.y * 2, 1));
	CHECK_NEAR(camera.getVolUnitsPerPix(), expected / 2.0, expected * 0.01);
}

TEST_CASE(Camera, VolUnitsPerPixIsPositiveWhenOriginIsBehindCamera)
{
	// Volume origin behind the eye: falls back to the near clipping plane
	Camera camera(Vec<float>(0.0f, 0.0f, -10.0f), Vec<float>(0.0f, 0.0f, -20.0f), upDir, viewport);

	const float unitsPerPix = camera.getVolUnitsPerPix();
	CHECK(std::isfinite(unitsPerPix));
	CHECK(unitsPerPix > 0.0f);
}

TEST_CASE(Camera, VolUnitsPerPixIsPositiveForOrthoAndTextCameras)
{
	OrthoCamera ortho(eyePos, origin, upDir, viewport);
	const float orthoUnits = ortho.getVolUnitsPerPix();
	CHECK(std::isfinite(orthoUnits));
	CHECK(orthoUnits > 0.0f);

	TextCamera text(eyePos, origin, upDir, viewport);
	const float textUnits = text.getVolUnitsPerPix();
	CHECK(std::isfinite(textUnits));
	CHECK(textUnits > 0.0f);
}
