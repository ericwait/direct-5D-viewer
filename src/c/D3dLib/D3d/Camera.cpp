////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#include "D3d/Camera.h"
#include "D3d/EigenHelpers.h"
#include "Global/Defines.h"

const float Camera::fovY = kPi / 4.0f;
const float Camera::farPlane = 25.0f;
const float Camera::defNearPlane = 0.1f;

Camera::Camera(Vec<float> cameraPositionIn, Vec<float> lookPositionIn, Vec<float> upDirectionIn, Vec<int> viewportSizeIn)
{
	viewportSize = viewportSizeIn;

	cameraPosition = defaultCameraPosition = cameraPositionIn;
	lookPosition = defaultLookPosition = lookPositionIn;
	upDirection = defaultUpDirection = upDirectionIn;

	nearZ = defNearPlane;

	updateViewTransform();
	updateProjectionTransform();
}

void Camera::move(Vec<float> delta)
{
	cameraPosition += delta;
	lookPosition += delta;

	updateViewTransform();
}

void Camera::setNearZ(float val)
{
	// A perspective projection requires nearZ > 0 (it is singular otherwise),
	// so clamp to a small positive value.
	constexpr float minNearZ = 1e-4f;
	nearZ = MAX(val, minNearZ);
	updateProjectionTransform();
}

void Camera::resetCamera()
{
	cameraPosition = defaultCameraPosition;
	lookPosition = defaultLookPosition;
	upDirection = defaultUpDirection;
	nearZ = defNearPlane;

	updateViewTransform();
	updateProjectionTransform();
}

void Camera::setCameraPosition(Vec<float> cameraPositionIn)
{
	cameraPosition = cameraPositionIn;
	updateViewTransform();
}

void Camera::setLookPosition(Vec<float> lookPositionIn)
{
	lookPosition = lookPositionIn;
	updateViewTransform();
}

void Camera::setUpDirection(Vec<float> upDirectionIn)
{
	upDirection = upDirectionIn;
	updateViewTransform();
}

void Camera::updateProjectionTransform()
{
	projectionTransform = perspectiveFovRH_ZO(fovY, (float)viewportSize.x/viewportSize.y, nearZ, farPlane);
}

void Camera::setViewportSize(Vec<int> viewportSizeIn)
{
	viewportSize = viewportSizeIn;

	updateViewTransform();
	updateProjectionTransform();
}


void Camera::setCamera(Vec<float> cameraPositionIn, Vec<float> lookPositionIn, Vec<float> upDirectionIn)
{
	cameraPosition = cameraPositionIn;
	lookPosition = lookPositionIn;
	upDirection = upDirectionIn;

	updateViewTransform();
}

void Camera::getRay(int iMouseX, int iMouseY, Vec<float>& pointOut, Vec<float>& directionOut)
{
	const float widthDiv = projectionTransform(0,0);
	const float heightDiv = projectionTransform(1,1);

	// Direction through the pixel in view space (looking down -Z)
	const Eigen::Vector3f viewSpaceDir(
		( ( ( 2.0f * iMouseX ) / viewportSize.x ) - 1 ) / widthDiv,
		-( ( ( 2.0f * iMouseY ) / viewportSize.y ) - 1 ) / heightDiv,
		-1.0f);

	// Inverted in double precision: see getVolUnitsPerPix()
	const Eigen::Matrix4f invView = viewTransform.cast<double>().inverse().cast<float>();

	const Eigen::Vector3f pickRayDir = transformNormal(invView, viewSpaceDir);
	const Eigen::Vector3f pickRayOrig = transformPoint(invView, Eigen::Vector3f::Zero());

	pointOut = Vec<float>(pickRayOrig.x(), pickRayOrig.y(), pickRayOrig.z());
	directionOut = Vec<float>(pickRayDir.x(), pickRayDir.y(), pickRayDir.z());
}

float Camera::getVolUnitsPerPix() const
{
	Eigen::Vector4f volOrg(0.0f,0.0f,0.0f,1.0f);
	Eigen::Vector4f projOrg = projectionTransform * viewTransform * volOrg;

	// If the volume center is behind the near clipping plane, use the near-clipping plane instead
	float z = projOrg.z() / projOrg.w();
	if ( z < 0.0f || projOrg.w() < 0.0f )
		z = 0.0f;

	const Eigen::Vector3f unitOutPt(2.0f/viewportSize.x, 0.0f, z);
	const Eigen::Vector3f unitOrigPt(0.0f, 0.0f, z);

	// Invert in double precision: pixel-scale transforms (e.g. TextCamera's view,
	// determinant ~1e-8) are well-conditioned but lose accuracy in a float inverse.
	const Eigen::Matrix4f invProjection = projectionTransform.cast<double>().inverse().cast<float>();
	const Eigen::Matrix4f invView = viewTransform.cast<double>().inverse().cast<float>();

	// One pixel step in clip space -> view space -> world/volume space
	const Eigen::Vector3f viewStep = transformPoint(invProjection, unitOutPt) - transformPoint(invProjection, unitOrigPt);
	const Eigen::Vector3f pixSizeVec = transformNormal(invView, viewStep);

	return pixSizeVec.norm();
}

void Camera::updateViewTransform()
{
	viewTransform = lookAtRH(
		Eigen::Vector3f(cameraPosition.x, cameraPosition.y, cameraPosition.z),
		Eigen::Vector3f(lookPosition.x, lookPosition.y, lookPosition.z),
		Eigen::Vector3f(upDirection.x, upDirection.y, upDirection.z));
}



OrthoCamera::OrthoCamera(Vec<float> cameraPositionIn, Vec<float> lookPositionIn, Vec<float> upDirectionIn, Vec<int> viewportSizeIn)
	: Camera(cameraPositionIn,lookPositionIn,upDirectionIn,viewportSizeIn)
{
	updateViewTransform();
	updateProjectionTransform();
}

void OrthoCamera::updateProjectionTransform()
{
	float orthoHeight = 2.0;
	float aspectRatio = ((FLOAT)viewportSize.x/(FLOAT)viewportSize.y);

	float widgetPixSize = 40.0;
	float widgetPixSpacing = 5.0;

	float widgetScale = widgetPixSize / ((float)viewportSize.y / 2.0f);
	float ctrY = ((widgetPixSize + widgetPixSpacing) / ((float)viewportSize.y / 2.0f)) - 1.0f;
	float ctrX = ((widgetPixSize + widgetPixSpacing) / ((float)viewportSize.x / 2.0f)) - 1.0f;

	// Applied right-to-left: project, shrink to the widget size, then move to the corner
	projectionTransform = translation(ctrX, ctrY, 0.0f) * scaling(widgetScale, widgetScale, 1.0f)
		* orthographicRH_ZO(aspectRatio*orthoHeight, orthoHeight, 0.01f, 100.0f);
}



TextCamera::TextCamera(Vec<float> cameraPos, Vec<float> lookPos, Vec<float> upVec, Vec<int> vpSize)
	: Camera(cameraPos, lookPos, upVec, vpSize)
{
	updateViewTransform();
	updateProjectionTransform();
}

void TextCamera::updateViewTransform()
{
	float ar = (float)viewportSize.x / viewportSize.y;

	float nearY = 2*nearZ*tan(fovY/2.0f);
	float nearX = ar * nearY;

	Vec<float> pixScale(nearX/viewportSize.x, nearY/viewportSize.y, 1.0f);
	Vec<float> offset(-nearX/2.0f, nearY/2.0f, -nearZ);

	// Pixel coordinates (y down) -> view space on the near plane: translation * scale
	viewTransform = Eigen::Matrix4f::Identity();
	viewTransform(0,0) = pixScale.x;
	viewTransform(1,1) = -pixScale.y;
	viewTransform(2,2) = pixScale.z;
	viewTransform(0,3) = offset.x;
	viewTransform(1,3) = offset.y;
	viewTransform(2,3) = offset.z;
}

void TextCamera::updateProjectionTransform()
{
	updateViewTransform();
	projectionTransform = perspectiveFovRH_ZO(fovY, (float)viewportSize.x/viewportSize.y, nearZ, farPlane);
}
