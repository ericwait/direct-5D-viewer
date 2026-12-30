////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#pragma once
#include "Global/Vec.h"
#include "D3d/Renderer.h"

#include <Eigen/Dense>

class Camera
{
public:
	Camera(Vec<float> cameraPositionIn, Vec<float> lookPositionIn, Vec<float> upDirectionIn, Vec<int> viewportSizeIn);
	virtual ~Camera() {}

	void move(Vec<float> delta);
	float getNearZ() const { return nearZ; }
	void setNearZ(float val);
	void resetCamera();
	void setCameraPosition(Vec<float> cameraPositionIn);
	void setLookPosition(Vec<float> lookPositionIn);
	void setUpDirection(Vec<float> upDirectionIn);
	void setCamera(Vec<float> cameraPositionIn, Vec<float> lookPositionIn, Vec<float> upDirectionIn);
	virtual void updateProjectionTransform();
	virtual void setViewportSize(Vec<int> viewportSizeIn);

	// Column-vector transforms (p' = M * p); see D3d/EigenHelpers.h for the conventions
	const Eigen::Matrix4f& getProjectionTransform() const {return projectionTransform;}
	const Eigen::Matrix4f& getViewTransform() const {return viewTransform;}
	void getRay(int iMouseX, int iMouseY, Vec<float>& pointOut, Vec<float>& directionOut);
	float getVolUnitsPerPix() const;

protected:
	Camera(){}

	static const float fovY;
	static const float farPlane;
	static const float defNearPlane;

	virtual void updateViewTransform();
	Vec<float> cameraPosition = Vec<float>(0.0);
	Vec<float> lookPosition   = Vec<float>(0.0);
	Vec<float> upDirection    = Vec<float>(0.0);

	Vec<float> defaultCameraPosition = Vec<float>(0.0);
	Vec<float> defaultLookPosition   = Vec<float>(0.0);
	Vec<float> defaultUpDirection    = Vec<float>(0.0);

	float nearZ;
	Vec<int> viewportSize = Vec<int>(0);

	Eigen::Matrix4f viewTransform;
	Eigen::Matrix4f projectionTransform;
};


class OrthoCamera : public Camera
{
public:
	OrthoCamera(Vec<float> cameraPostionIn, Vec<float> lookPostionIn, Vec<float> upDirectionIn, Vec<int> viewportSizeIn);

	void updateProjectionTransform();

private:
	OrthoCamera(){}
};

class TextCamera : public Camera
{
public:
	TextCamera(Vec<float> cameraPos, Vec<float> lookPos, Vec<float> upVec, Vec<int> vpSize);

	virtual void updateProjectionTransform();

private:
	TextCamera(){}

	virtual void updateViewTransform();
};
