#include "D3d/RenderTarget.h"
#include "Rhi/IGpuDevice.h"
#include "Global/ErrorMsg.h"

#include <stdexcept>


const GpuTextureFormat SwapChainTarget::format = GpuTextureFormat::BGRA8Unorm;


SwapChainTarget::SwapChainTarget(Renderer* rendererIn, void* nativeWindowHandle, size_t width, size_t height)
	: renderer(rendererIn), dims(Vec<size_t>(width,height,1))
{
	swapChain = renderer->getDevice()->createSwapChain(nativeWindowHandle, (uint32_t)dims.x, (uint32_t)dims.y, format);
	if ( !swapChain )
		throw std::runtime_error("Unable to create swap chain!");

	if ( !getRenderTarget() )
		throw std::runtime_error("Unable to get swap-chain back buffer!");
}

GpuRenderTargetHandle SwapChainTarget::getRenderTarget()
{
	// The back-buffer target is owned by the swap chain and survives resizes
	return renderer->getDevice()->getSwapChainRenderTarget(swapChain);
}

void SwapChainTarget::resizeTarget(size_t width, size_t height)
{
	Vec<size_t> newDims(width, height, 1);
	if ( newDims == dims )
		return;

	dims = newDims;

	// The device releases its back-buffer references, resizes, and rebuilds the target
	if ( !renderer->getDevice()->resizeSwapChain(swapChain, (uint32_t)dims.x, (uint32_t)dims.y) )
		sendErrMessage(renderer->getContext(), "Unable to resize swap chain!");
}

void SwapChainTarget::present(uint32_t syncInterval) const
{
	renderer->getDevice()->presentSwapChain(swapChain, syncInterval);
}

SwapChainTarget::~SwapChainTarget()
{
	if ( swapChain )
		renderer->getDevice()->destroySwapChain(swapChain);

	swapChain = GpuSwapChainHandle();
}



const GpuTextureFormat ReadbackRenderTarget::format = GpuTextureFormat::RGBA8Unorm;


ReadbackRenderTarget::ReadbackRenderTarget(Renderer* rendererIn, size_t width, size_t height)
	: renderer(rendererIn), dims(Vec<size_t>(width, height, 1))
{
	bool created = createBuffers();
	if ( !created )
		throw std::runtime_error("Unable to create readback texture!");
}

ReadbackRenderTarget::~ReadbackRenderTarget()
{
	clearBuffers();
}

bool ReadbackRenderTarget::clearBuffers()
{
	if ( renderTarget )
		renderer->getDevice()->destroyRenderTarget(renderTarget);

	renderTarget = GpuRenderTargetHandle();

	return true;
}

bool ReadbackRenderTarget::createBuffers()
{
	// The device pairs the render surface with a CPU-readable staging copy
	renderTarget = renderer->getDevice()->createReadbackTarget((uint32_t)dims.x, (uint32_t)dims.y, format);

	return (bool)renderTarget;
}

void ReadbackRenderTarget::resizeTarget(size_t width, size_t height)
{
	dims = Vec<size_t>(width, height, 1);
	clearBuffers();
	if ( !createBuffers() )
		sendErrMessage(renderer->getContext(), "Unable to resize readback texture!");
}

bool ReadbackRenderTarget::capture(std::vector<uint8_t>& pixelsOut)
{
	if ( !renderer->getDevice()->readbackRenderTarget(renderTarget, pixelsOut) )
		return false;

	return pixelsOut.size() == pixelSize * dims.product();
}
