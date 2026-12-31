#pragma once

#include "D3d/Renderer.h"
#include "Rhi/GpuTypes.h"

class DepthTarget
{
public:
	virtual GpuDepthTargetHandle getDepthTarget() = 0;
	virtual void resizeDepth(size_t width, size_t height) = 0;

	virtual ~DepthTarget(){}
};

class RenderDepthTarget : public DepthTarget
{
public:
	RenderDepthTarget(Renderer* renderer, size_t width, size_t height);

	virtual GpuDepthTargetHandle getDepthTarget(){return depthTarget;}
	virtual void resizeDepth(size_t width, size_t height);
	virtual ~RenderDepthTarget();

private:
	void initDepthTarget();
	void releaseDepthTarget();


	Renderer* renderer = nullptr;
	Vec<size_t> dims = Vec<size_t>(0,0,0);

	GpuDepthTargetHandle depthTarget;
};
