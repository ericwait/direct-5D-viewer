#include "D3d/DepthTarget.h"
#include "Rhi/IGpuDevice.h"

#include "Global/ErrorMsg.h"

RenderDepthTarget::RenderDepthTarget(Renderer* renderer, size_t width, size_t height)
	: renderer(renderer), dims(Vec<size_t>(width,height,1))
{
	initDepthTarget();
}

void RenderDepthTarget::initDepthTarget()
{
	depthTarget = renderer->getDevice()->createDepthTarget((uint32_t)dims.x, (uint32_t)dims.y);
	if ( !depthTarget )
		sendErrMessage(renderer->getContext(), "Unable to create depth target!");
}

void RenderDepthTarget::releaseDepthTarget()
{
	if ( depthTarget )
		renderer->getDevice()->destroyDepthTarget(depthTarget);

	depthTarget = GpuDepthTargetHandle();
}

void RenderDepthTarget::resizeDepth(size_t width, size_t height)
{
	Vec<size_t> newDims(width, height, 1);
	if ( newDims == dims )
		return;

	dims = newDims;

	releaseDepthTarget();
	initDepthTarget();
}

RenderDepthTarget::~RenderDepthTarget()
{
	releaseDepthTarget();
}
