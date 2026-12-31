#pragma once

#include "D3d/Renderer.h"
#include "Rhi/GpuTypes.h"

#include <cstdint>
#include <vector>

class RenderTarget
{
public:
	virtual GpuRenderTargetHandle getRenderTarget() = 0;
	virtual void resizeTarget(size_t width, size_t height) = 0;

	virtual ~RenderTarget(){}
};


class SwapChainTarget : public RenderTarget
{
public:
	// nativeWindowHandle is the platform's opaque window handle; null creates a
	// windowless swap chain.
	SwapChainTarget(Renderer* rendererIn, void* nativeWindowHandle, size_t width, size_t height);

	virtual GpuRenderTargetHandle getRenderTarget();
	virtual void resizeTarget(size_t width, size_t height);
	virtual ~SwapChainTarget();

	void present(uint32_t syncInterval) const;

private:
	static const GpuTextureFormat format;

	Renderer* renderer;
	Vec<size_t> dims;

	GpuSwapChainHandle swapChain;
};

class ReadbackRenderTarget: public RenderTarget
{
public:
	ReadbackRenderTarget(Renderer* rendererIn, size_t width, size_t height);
	virtual ~ReadbackRenderTarget();

	virtual GpuRenderTargetHandle getRenderTarget() { return renderTarget; }

	virtual void resizeTarget(size_t width, size_t height);

	Vec<size_t> getDims() { return dims; }

	// Bytes per pixel of the captured image (RGBA)
	static const size_t pixelSize = 4;

	// Reads the rendered image back as tightly packed RGBA rows
	bool capture(std::vector<uint8_t>& pixelsOut);

private:
	bool createBuffers();
	bool clearBuffers();

	static const GpuTextureFormat format;

	Renderer* renderer;
	Vec<size_t> dims;

	GpuRenderTargetHandle renderTarget;
};
