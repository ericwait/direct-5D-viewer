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

#include <DirectXMath.h>

#include <cmath>

// Cameras are pure math (DirectXMath + Eigen): no device, window, or the global
// camera pointers are involved.

namespace
{
	const double tol = 1e-4;

	const Vec<float> eyePos(0.0f, 0.0f, 10.0f);
	const Vec<float> origin(0.0f, 0.0f, 0.0f);
	const Vec<float> upDir(0.0f, 1.0f, 0.0f);
	// Only x (width) and y (height) are used by the cameras
	const Vec<int> viewport(800, 600, 1);

	// Matches Camera::fovY
	const double fovY = DirectX::XM_PI / 4.0;

	void checkFiniteNonZero(DirectX::XMMATRIX matrix)
	{
		DirectX::XMFLOAT4X4 m;
		DirectX::XMStoreFloat4x4(&m, matrix);

		bool allFinite = true;
		bool anyNonZero = false;
		for ( int r = 0; r < 4; ++r )
		{
			for ( int c = 0; c < 4; ++c )
			{
				allFinite = allFinite && std::isfinite(m.m[r][c]);
				anyNonZero = anyNonZero || (m.m[r][c] != 0.0f);
			}
		}

		CHECK(allFinite);
		CHECK(anyNonZero);

		// A usable transform must also be invertible
		const float det = DirectX::XMVectorGetX(DirectX::XMMatrixDeterminant(matrix));
		CHECK(std::isfinite(det));
		CHECK(det != 0.0f);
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
		const DirectX::XMFLOAT3 point(worldPoint.x, worldPoint.y, worldPoint.z);
		const DirectX::XMVECTOR result = DirectX::XMVector3TransformCoord(DirectX::XMLoadFloat3(&point), camera.getViewTransform());

		return Vec<float>(DirectX::XMVectorGetX(result), DirectX::XMVectorGetY(result), DirectX::XMVectorGetZ(result));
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
	DirectX::XMFLOAT4X4 proj;
	DirectX::XMStoreFloat4x4(&proj, camera.getProjectionTransform());
	CHECK_EQ(proj.m[0][3], 0.0f);
	CHECK_EQ(proj.m[1][3], 0.0f);
	CHECK_EQ(proj.m[2][3], 0.0f);
	CHECK_EQ(proj.m[3][3], 1.0f);
}

TEST_CASE(Camera, TextMatricesAreFiniteAndNonZero)
{
	TextCamera camera(eyePos, origin, upDir, viewport);

	checkFiniteNonZero(camera.getViewTransform());
	checkFiniteNonZero(camera.getProjectionTransform());

	// The text view maps pixel coordinates onto the near plane: the viewport's
	// top-left and bottom-right pixels land on opposite clip-space corners.
	const DirectX::XMMATRIX viewProj = DirectX::XMMatrixMultiply(camera.getViewTransform(), camera.getProjectionTransform());

	const DirectX::XMFLOAT3 topLeft(0.0f, 0.0f, 0.0f);
	const DirectX::XMFLOAT3 bottomRight(static_cast<float>(viewport.x), static_cast<float>(viewport.y), 0.0f);
	const DirectX::XMVECTOR clipTopLeft = DirectX::XMVector3TransformCoord(DirectX::XMLoadFloat3(&topLeft), viewProj);
	const DirectX::XMVECTOR clipBottomRight = DirectX::XMVector3TransformCoord(DirectX::XMLoadFloat3(&bottomRight), viewProj);

	CHECK_NEAR(DirectX::XMVectorGetX(clipTopLeft), -1.0, tol);
	CHECK_NEAR(DirectX::XMVectorGetY(clipTopLeft), 1.0, tol);
	CHECK_NEAR(DirectX::XMVectorGetX(clipBottomRight), 1.0, tol);
	CHECK_NEAR(DirectX::XMVectorGetY(clipBottomRight), -1.0, tol);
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

	DirectX::XMFLOAT4X4 defaultProj;
	DirectX::XMStoreFloat4x4(&defaultProj, camera.getProjectionTransform());
	const float defaultNearZ = camera.getNearZ();
	CHECK(defaultNearZ > 0.0f);

	// Disturb everything resetCamera() is responsible for
	camera.setCamera(Vec<float>(5.0f, 5.0f, 5.0f), Vec<float>(1.0f, 0.0f, 0.0f), Vec<float>(0.0f, 0.0f, 1.0f));
	camera.setNearZ(2.0f);
	CHECK_EQ(camera.getNearZ(), 2.0f);

	DirectX::XMFLOAT4X4 changedProj;
	DirectX::XMStoreFloat4x4(&changedProj, camera.getProjectionTransform());
	CHECK(changedProj.m[2][2] != defaultProj.m[2][2]);

	camera.resetCamera();

	CHECK_EQ(camera.getNearZ(), defaultNearZ);
	checkCenterRay(camera, eyePos, origin - eyePos);

	DirectX::XMFLOAT4X4 resetProj;
	DirectX::XMStoreFloat4x4(&resetProj, camera.getProjectionTransform());
	for ( int r = 0; r < 4; ++r )
	{
		for ( int c = 0; c < 4; ++c )
			CHECK_EQ(resetProj.m[r][c], defaultProj.m[r][c]);
	}
}

TEST_CASE(Camera, SetNearZClampsToPositiveValue)
{
	// Regression: setNearZ used to clamp to 0, which makes XMMatrixPerspectiveFovRH
	// assert (NearZ > 0) in Debug builds and yields a singular projection in Release.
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
