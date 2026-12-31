////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#include "Rhi/Dx11Device.h"

#ifdef _WIN32

#include <d3dcompiler.h>

#include <cstdio>
#include <cstring>

// The backend names its own system libraries so that nothing outside of this
// file has to know which graphics API is in use.
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

namespace
{
	// Swap chains are flip-model with two back buffers
	const UINT swapChainBufferCount = 2;
	const UINT swapChainFlags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;

	// Depth targets keep the renderer's long-standing 32-bit float depth format
	const DXGI_FORMAT depthTargetFormat = DXGI_FORMAT_D32_FLOAT;

	const UINT vertexConstantSlot = 0;
	const UINT pixelConstantSlot = 1;

	template <typename T>
	void safeRelease(T*& p)
	{
		if ( p != nullptr )
		{
			p->Release();
			p = nullptr;
		}
	}

	DXGI_FORMAT toDxgiFormat(GpuTextureFormat format)
	{
		switch ( format )
		{
		case GpuTextureFormat::R8Unorm:			return DXGI_FORMAT_R8_UNORM;
		case GpuTextureFormat::R16Unorm:		return DXGI_FORMAT_R16_UNORM;
		case GpuTextureFormat::R32Float:		return DXGI_FORMAT_R32_FLOAT;
		case GpuTextureFormat::RGBA8Unorm:		return DXGI_FORMAT_R8G8B8A8_UNORM;
		case GpuTextureFormat::BGRA8Unorm:		return DXGI_FORMAT_B8G8R8A8_UNORM;
		case GpuTextureFormat::D24UnormS8Uint:	return DXGI_FORMAT_D24_UNORM_S8_UINT;
		}

		return DXGI_FORMAT_UNKNOWN;
	}

	DXGI_FORMAT toFloatVectorFormat(uint32_t floatCount)
	{
		switch ( floatCount )
		{
		case 1:	return DXGI_FORMAT_R32_FLOAT;
		case 2:	return DXGI_FORMAT_R32G32_FLOAT;
		case 3:	return DXGI_FORMAT_R32G32B32_FLOAT;
		case 4:	return DXGI_FORMAT_R32G32B32A32_FLOAT;
		}

		return DXGI_FORMAT_UNKNOWN;
	}

	// "<what> failed (0x8xxxxxxx): <system description>"
	std::string describeFailure(const char* what, HRESULT hr)
	{
		char code[32];
		std::snprintf(code, sizeof(code), "0x%08lX", static_cast<unsigned long>(hr));

		std::string text = std::string(what) + " failed (" + code + ")";

		char sysMsg[512];
		DWORD len = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, static_cast<DWORD>(hr),
			0, sysMsg, static_cast<DWORD>(sizeof(sysMsg)), nullptr);

		while ( len > 0 && (sysMsg[len-1] == '\n' || sysMsg[len-1] == '\r' || sysMsg[len-1] == ' ' || sysMsg[len-1] == '.') )
			--len;

		if ( len > 0 )
			text += ": " + std::string(sysMsg, len);

		return text;
	}

	// Resource creation reports failure through an empty handle; the reason is
	// only available here, so leave it on stderr for diagnosis.
	void logFailure(const char* what, HRESULT hr)
	{
		std::fprintf(stderr, "Dx11Device: %s\n", describeFailure(what, hr).c_str());
	}

	// Compiles HLSL source. Returns null and fills errorOut on failure.
	ID3DBlob* compileShader(const std::string& source, const std::string& entryPoint, const char* shaderModel, std::string& errorOut)
	{
		DWORD shaderFlags = D3DCOMPILE_ENABLE_STRICTNESS;
#if defined( DEBUG ) || defined( _DEBUG )
		// Embed debug information in the shaders. This improves the shader
		// debugging experience, but still allows the shaders to be optimized and
		// to run exactly the way they will run in a release configuration.
		shaderFlags |= D3DCOMPILE_DEBUG;
#endif

		ID3DBlob* errBlob = nullptr;
		ID3DBlob* shaderBlob = nullptr;
		HRESULT hr = D3DCompile(source.c_str(), source.length(), nullptr, nullptr, nullptr, entryPoint.c_str(), shaderModel,
			shaderFlags, 0, &shaderBlob, &errBlob);

		if ( FAILED(hr) )
		{
			if ( errBlob != nullptr )
			{
				// The blob is a null-terminated string, but do not rely on the terminator
				errorOut.assign(static_cast<const char*>(errBlob->GetBufferPointer()), errBlob->GetBufferSize());
				while ( !errorOut.empty() && (errorOut.back() == '\0' || errorOut.back() == '\n' || errorOut.back() == '\r') )
					errorOut.pop_back();
			}
			else
			{
				errorOut = describeFailure("D3DCompile", hr);
			}

			safeRelease(errBlob);
			safeRelease(shaderBlob);

			return nullptr;
		}

		safeRelease(errBlob);

		return shaderBlob;
	}
}

Dx11Device::Dx11Device() = default;

Dx11Device::~Dx11Device()
{
	releaseAll();
}

bool Dx11Device::initialize(std::string& errorOut)
{
	if ( device != nullptr )
		return true;

	HRESULT hr = E_FAIL;
	UINT createDeviceFlags = 0;
#ifdef _DEBUG
	createDeviceFlags = D3D11_CREATE_DEVICE_DEBUG;
#endif

	const D3D_DRIVER_TYPE driverTypes[] = {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP, D3D_DRIVER_TYPE_REFERENCE};
	const D3D_FEATURE_LEVEL featureLevels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};

	// The debug layer is an optional Windows component: when it is not installed
	// device creation fails outright, so try once more without it.
	const UINT flagAttempts[] = {createDeviceFlags, 0};
	const size_t numFlagAttempts = (createDeviceFlags != 0) ? 2 : 1;

	for ( size_t attempt = 0; attempt < numFlagAttempts && FAILED(hr); ++attempt )
	{
		for ( D3D_DRIVER_TYPE driverType : driverTypes )
		{
			hr = D3D11CreateDevice(nullptr, driverType, nullptr, flagAttempts[attempt], featureLevels, ARRAYSIZE(featureLevels),
				D3D11_SDK_VERSION, &device, &featureLevel, &context);

			if ( SUCCEEDED(hr) )
				break;
		}
	}

	if ( FAILED(hr) )
	{
		errorOut = describeFailure("D3D11CreateDevice", hr);
		releaseAll();
		return false;
	}

	// Get a hold of the IDXGIFactory2 factory that created the device. Necessary for making new swap chains.
	IDXGIDevice2* pDXGIDevice2 = nullptr;
	hr = device->QueryInterface(__uuidof(IDXGIDevice2), reinterpret_cast<void**>(&pDXGIDevice2));
	if ( FAILED(hr) )
	{
		errorOut = describeFailure("Query for IDXGIDevice2", hr);
		releaseAll();
		return false;
	}

	IDXGIAdapter* pDXGIAdapter = nullptr;
	hr = pDXGIDevice2->GetParent(__uuidof(IDXGIAdapter), reinterpret_cast<void**>(&pDXGIAdapter));
	safeRelease(pDXGIDevice2);
	if ( FAILED(hr) )
	{
		errorOut = describeFailure("Query for IDXGIAdapter", hr);
		releaseAll();
		return false;
	}

	hr = pDXGIAdapter->GetParent(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory));
	safeRelease(pDXGIAdapter);
	if ( FAILED(hr) )
	{
		errorOut = describeFailure("Query for IDXGIFactory2", hr);
		releaseAll();
		return false;
	}

	if ( !createBlendState() )
	{
		errorOut = "Unable to create the alpha blend state";
		releaseAll();
		return false;
	}

	return true;
}

// Standard (non-premultiplied) alpha blending, bound for the life of the device
bool Dx11Device::createBlendState()
{
	D3D11_BLEND_DESC blendDesc;
	ZeroMemory(&blendDesc, sizeof(blendDesc));
	blendDesc.AlphaToCoverageEnable = FALSE;
	blendDesc.IndependentBlendEnable = FALSE;
	blendDesc.RenderTarget[0].BlendEnable = TRUE;
	blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
	blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
	blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;

	blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_SRC_ALPHA;
	blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
	blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
	blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;

	HRESULT hr = device->CreateBlendState(&blendDesc, &blendState);
	if ( FAILED(hr) )
	{
		logFailure("CreateBlendState", hr);
		return false;
	}

	context->OMSetBlendState(blendState, nullptr, 0xffffffff);
	return true;
}

void Dx11Device::flush()
{
	if ( context == nullptr )
		return;

	context->ClearState();
	context->Flush();
}

void Dx11Device::releaseRenderTarget(RenderTargetEntry& entry)
{
	safeRelease(entry.view);
	safeRelease(entry.renderSurface);
	safeRelease(entry.stagingSurface);
}

void Dx11Device::releaseAll()
{
	// Drop the context's references to anything that is about to be released
	flush();

	for ( auto& it : buffers )
		safeRelease(it.second.buffer);
	buffers.clear();

	for ( auto& it : textures )
		safeRelease(it.second);
	textures.clear();

	for ( auto& it : samplers )
		safeRelease(it.second);
	samplers.clear();

	for ( auto& it : vertexShaders )
	{
		safeRelease(it.second.shader);
		safeRelease(it.second.layout);
	}
	vertexShaders.clear();

	for ( auto& it : pixelShaders )
		safeRelease(it.second);
	pixelShaders.clear();

	for ( auto& it : rasterStates )
		safeRelease(it.second);
	rasterStates.clear();
	rasterStateCache.clear();

	for ( auto& it : depthStencilStates )
		safeRelease(it.second);
	depthStencilStates.clear();
	depthStencilStateCache.clear();

	// Back-buffer views must go before their swap chains
	for ( auto& it : renderTargets )
		releaseRenderTarget(it.second);
	renderTargets.clear();

	for ( auto& it : depthTargets )
		safeRelease(it.second);
	depthTargets.clear();

	for ( auto& it : swapChains )
		safeRelease(it.second.swapChain);
	swapChains.clear();

	safeRelease(blendState);

	safeRelease(factory);
	safeRelease(context);
	safeRelease(device);
}

//////////////////////////////////////////////////////////////////////////
// Swap chains
//////////////////////////////////////////////////////////////////////////

ID3D11RenderTargetView* Dx11Device::createBackBufferView(IDXGISwapChain1* swapChain)
{
	ID3D11Texture2D* backBuffer = nullptr;
	HRESULT hr = swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer));
	if ( FAILED(hr) )
	{
		logFailure("Swap chain GetBuffer", hr);
		return nullptr;
	}

	// Create a render target view using the swap chain's back buffer
	ID3D11RenderTargetView* view = nullptr;
	hr = device->CreateRenderTargetView(backBuffer, nullptr, &view);
	safeRelease(backBuffer);
	if ( FAILED(hr) )
	{
		logFailure("CreateRenderTargetView (back buffer)", hr);
		return nullptr;
	}

	return view;
}

// A plain render-target texture standing in for a swap chain's back buffer
bool Dx11Device::createOffscreenSurface(uint32_t width, uint32_t height, DXGI_FORMAT format, ID3D11Texture2D** surfaceOut, ID3D11RenderTargetView** viewOut)
{
	D3D11_TEXTURE2D_DESC desc;
	ZeroMemory(&desc, sizeof(desc));
	desc.Format = format;
	desc.Width = (width > 0) ? width : 1;
	desc.Height = (height > 0) ? height : 1;
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.SampleDesc.Count = 1;
	desc.SampleDesc.Quality = 0;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_RENDER_TARGET;
	desc.CPUAccessFlags = 0;
	desc.MiscFlags = 0;

	ID3D11Texture2D* surface = nullptr;
	HRESULT hr = device->CreateTexture2D(&desc, nullptr, &surface);
	if ( FAILED(hr) )
	{
		logFailure("CreateTexture2D (offscreen swap chain)", hr);
		return false;
	}

	ID3D11RenderTargetView* view = nullptr;
	hr = device->CreateRenderTargetView(surface, nullptr, &view);
	if ( FAILED(hr) )
	{
		logFailure("CreateRenderTargetView (offscreen swap chain)", hr);
		safeRelease(surface);
		return false;
	}

	*surfaceOut = surface;
	*viewOut = view;

	return true;
}

GpuSwapChainHandle Dx11Device::createSwapChain(void* nativeWindowHandle, uint32_t width, uint32_t height, GpuTextureFormat format)
{
	if ( device == nullptr || factory == nullptr )
		return GpuSwapChainHandle();

	HWND hWnd = static_cast<HWND>(nativeWindowHandle);

	DXGI_SWAP_CHAIN_DESC1 swapDesc;
	ZeroMemory(&swapDesc, sizeof(swapDesc));

	swapDesc.Width = width;
	swapDesc.Height = height;
	swapDesc.Format = toDxgiFormat(format);

	swapDesc.Stereo = FALSE;

	swapDesc.SampleDesc.Count = 1;
	swapDesc.SampleDesc.Quality = 0;

	swapDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;

	swapDesc.BufferCount = swapChainBufferCount;
	swapDesc.Scaling = DXGI_SCALING_STRETCH;
	swapDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;

	// TODO: Which alpha mode is desired?
	swapDesc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

	IDXGISwapChain1* swapChain = nullptr;
	HRESULT hr = E_FAIL;
	if ( hWnd != nullptr )
	{
		// TODO: We may not need mode-switch capability
		swapDesc.Flags = swapChainFlags;
		hr = factory->CreateSwapChainForHwnd(device, hWnd, &swapDesc, nullptr, nullptr, &swapChain);
		if ( FAILED(hr) || swapChain == nullptr )
		{
			logFailure("CreateSwapChainForHwnd", hr);
			safeRelease(swapChain);
			return GpuSwapChainHandle();
		}
	}
	else
	{
		// Windowless: a composition swap chain where the system provides one.
		// Failing here is not an error; the offscreen fallback below takes over.
		hr = factory->CreateSwapChainForComposition(device, &swapDesc, nullptr, &swapChain);
		if ( FAILED(hr) )
			safeRelease(swapChain);
	}

	RenderTargetEntry target;
	if ( swapChain != nullptr )
	{
		target.view = createBackBufferView(swapChain);
		if ( target.view == nullptr )
		{
			safeRelease(swapChain);

			// A window's swap chain has no stand-in
			if ( hWnd != nullptr )
				return GpuSwapChainHandle();
		}
	}

	if ( swapChain == nullptr )
	{
		// Headless fallback: render into an offscreen texture that is never presented
		if ( !createOffscreenSurface(width, height, swapDesc.Format, &target.renderSurface, &target.view) )
			return GpuSwapChainHandle();
	}

	target.width = width;
	target.height = height;
	target.format = format;
	target.ownedBySwapChain = true;

	SwapChainEntry entry;
	entry.swapChain = swapChain;
	entry.format = swapDesc.Format;
	entry.renderTarget.id = newId();
	renderTargets.emplace(entry.renderTarget.id, target);

	GpuSwapChainHandle handle;
	handle.id = newId();
	swapChains.emplace(handle.id, entry);

	return handle;
}

bool Dx11Device::resizeSwapChain(GpuSwapChainHandle sc, uint32_t width, uint32_t height)
{
	auto scIt = swapChains.find(sc.id);
	if ( scIt == swapChains.end() )
		return false;

	SwapChainEntry& entry = scIt->second;
	auto rtIt = renderTargets.find(entry.renderTarget.id);
	if ( rtIt == renderTargets.end() )
		return false;

	RenderTargetEntry& target = rtIt->second;

	if ( entry.swapChain == nullptr )
	{
		// Offscreen swap chain: build the replacement first so that a failure
		// leaves the old surface in place
		ID3D11Texture2D* newSurface = nullptr;
		ID3D11RenderTargetView* newView = nullptr;
		if ( !createOffscreenSurface(width, height, entry.format, &newSurface, &newView) )
			return false;

		// The old view may still be bound as the output target
		context->OMSetRenderTargets(0, nullptr, nullptr);

		safeRelease(target.view);
		safeRelease(target.renderSurface);

		target.renderSurface = newSurface;
		target.view = newView;
		target.width = width;
		target.height = height;

		return true;
	}

	// Release all direct and indirect references to the back buffers; the resize fails otherwise
	safeRelease(target.view);

	HRESULT hr = entry.swapChain->ResizeBuffers(swapChainBufferCount, width, height, entry.format, swapChainFlags);
	if ( FAILED(hr) )
		logFailure("Swap chain ResizeBuffers", hr);
	else
	{
		target.width = width;
		target.height = height;
	}

	// Reinitialize the render target view on the (possibly unchanged) back buffer
	target.view = createBackBufferView(entry.swapChain);

	return SUCCEEDED(hr) && target.view != nullptr;
}

GpuRenderTargetHandle Dx11Device::getSwapChainRenderTarget(GpuSwapChainHandle sc)
{
	auto it = swapChains.find(sc.id);
	if ( it == swapChains.end() )
		return GpuRenderTargetHandle();

	return it->second.renderTarget;
}

void Dx11Device::presentSwapChain(GpuSwapChainHandle sc, uint32_t syncInterval)
{
	auto it = swapChains.find(sc.id);
	if ( it == swapChains.end() )
		return;

	// An offscreen swap chain has nothing to present to
	if ( it->second.swapChain == nullptr )
		return;

	it->second.swapChain->Present(syncInterval, 0);
}

void Dx11Device::destroySwapChain(GpuSwapChainHandle sc)
{
	auto it = swapChains.find(sc.id);
	if ( it == swapChains.end() )
		return;

	auto rtIt = renderTargets.find(it->second.renderTarget.id);
	if ( rtIt != renderTargets.end() )
	{
		releaseRenderTarget(rtIt->second);
		renderTargets.erase(rtIt);
	}

	safeRelease(it->second.swapChain);
	swapChains.erase(it);
}

//////////////////////////////////////////////////////////////////////////
// Offscreen readback render targets
//////////////////////////////////////////////////////////////////////////

GpuRenderTargetHandle Dx11Device::createReadbackTarget(uint32_t width, uint32_t height, GpuTextureFormat format)
{
	if ( device == nullptr )
		return GpuRenderTargetHandle();

	// Shared description info
	D3D11_TEXTURE2D_DESC desc;
	ZeroMemory(&desc, sizeof(desc));
	desc.Format = toDxgiFormat(format);
	desc.Width = width;
	desc.Height = height;
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.SampleDesc.Count = 1;
	desc.SampleDesc.Quality = 0;
	desc.MiscFlags = 0;

	// Render-texture descriptor
	D3D11_TEXTURE2D_DESC renderDesc(desc);
	renderDesc.Usage = D3D11_USAGE_DEFAULT;
	renderDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
	renderDesc.CPUAccessFlags = 0;

	// Readback staging texture descriptor
	D3D11_TEXTURE2D_DESC stagingDesc(desc);
	stagingDesc.Usage = D3D11_USAGE_STAGING;
	stagingDesc.BindFlags = 0;
	stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

	RenderTargetEntry entry;
	entry.width = width;
	entry.height = height;
	entry.format = format;

	HRESULT hr = device->CreateTexture2D(&renderDesc, nullptr, &entry.renderSurface);
	if ( FAILED(hr) )
	{
		logFailure("CreateTexture2D (readback surface)", hr);
		return GpuRenderTargetHandle();
	}

	hr = device->CreateRenderTargetView(entry.renderSurface, nullptr, &entry.view);
	if ( FAILED(hr) )
	{
		logFailure("CreateRenderTargetView (readback surface)", hr);
		releaseRenderTarget(entry);
		return GpuRenderTargetHandle();
	}

	hr = device->CreateTexture2D(&stagingDesc, nullptr, &entry.stagingSurface);
	if ( FAILED(hr) )
	{
		logFailure("CreateTexture2D (readback staging)", hr);
		releaseRenderTarget(entry);
		return GpuRenderTargetHandle();
	}

	GpuRenderTargetHandle handle;
	handle.id = newId();
	renderTargets.emplace(handle.id, entry);

	return handle;
}

bool Dx11Device::readbackRenderTarget(GpuRenderTargetHandle rt, std::vector<uint8_t>& outPixels)
{
	auto it = renderTargets.find(rt.id);
	if ( it == renderTargets.end() )
		return false;

	const RenderTargetEntry& entry = it->second;
	if ( entry.renderSurface == nullptr || entry.stagingSurface == nullptr )
		return false;

	context->CopyResource(entry.stagingSurface, entry.renderSurface);

	D3D11_MAPPED_SUBRESOURCE resource;
	HRESULT hr = context->Map(entry.stagingSurface, 0, D3D11_MAP_READ, 0, &resource);
	if ( FAILED(hr) )
	{
		logFailure("Map (readback staging)", hr);
		return false;
	}

	const size_t outPitch = static_cast<size_t>(gpuFormatBytesPerPixel(entry.format)) * entry.width;
	outPixels.resize(outPitch * entry.height);

	uint8_t* outLine = outPixels.data();
	const uint8_t* inLine = static_cast<const uint8_t*>(resource.pData);
	for ( uint32_t i = 0; i < entry.height; ++i )
	{
		std::memcpy(outLine, inLine, outPitch);
		inLine += resource.RowPitch;
		outLine += outPitch;
	}

	context->Unmap(entry.stagingSurface, 0);

	return true;
}

void Dx11Device::destroyRenderTarget(GpuRenderTargetHandle rt)
{
	auto it = renderTargets.find(rt.id);
	if ( it == renderTargets.end() )
		return;

	// Back-buffer targets are destroyed with their swap chain
	if ( it->second.ownedBySwapChain )
		return;

	releaseRenderTarget(it->second);
	renderTargets.erase(it);
}

//////////////////////////////////////////////////////////////////////////
// Depth targets
//////////////////////////////////////////////////////////////////////////

GpuDepthTargetHandle Dx11Device::createDepthTarget(uint32_t width, uint32_t height)
{
	if ( device == nullptr )
		return GpuDepthTargetHandle();

	D3D11_TEXTURE2D_DESC desc;
	ZeroMemory(&desc, sizeof(desc));

	desc.Format = depthTargetFormat;
	desc.Width = width;
	desc.Height = height;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
	desc.CPUAccessFlags = 0;
	desc.MiscFlags = 0;

	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.SampleDesc.Count = 1;
	desc.SampleDesc.Quality = 0;

	ID3D11Texture2D* depthTexture = nullptr;
	HRESULT hr = device->CreateTexture2D(&desc, nullptr, &depthTexture);
	if ( FAILED(hr) )
	{
		logFailure("CreateTexture2D (depth)", hr);
		return GpuDepthTargetHandle();
	}

	// The view keeps the texture alive
	ID3D11DepthStencilView* depthView = nullptr;
	hr = device->CreateDepthStencilView(depthTexture, nullptr, &depthView);
	safeRelease(depthTexture);
	if ( FAILED(hr) )
	{
		logFailure("CreateDepthStencilView", hr);
		return GpuDepthTargetHandle();
	}

	GpuDepthTargetHandle handle;
	handle.id = newId();
	depthTargets.emplace(handle.id, depthView);

	return handle;
}

void Dx11Device::destroyDepthTarget(GpuDepthTargetHandle dt)
{
	auto it = depthTargets.find(dt.id);
	if ( it == depthTargets.end() )
		return;

	safeRelease(it->second);
	depthTargets.erase(it);
}

//////////////////////////////////////////////////////////////////////////
// Buffers
//////////////////////////////////////////////////////////////////////////

GpuBufferHandle Dx11Device::createBuffer(GpuBufferUsage usage, GpuBufferAccess access, size_t byteSize, const void* initData)
{
	if ( device == nullptr || byteSize == 0 )
		return GpuBufferHandle();

	if ( access == GpuBufferAccess::Immutable && initData == nullptr )
		return GpuBufferHandle();

	D3D11_BUFFER_DESC bufferDesc;
	ZeroMemory(&bufferDesc, sizeof(bufferDesc));
	bufferDesc.ByteWidth = static_cast<UINT>(byteSize);
	bufferDesc.MiscFlags = 0;
	bufferDesc.StructureByteStride = 0;

	switch ( usage )
	{
	case GpuBufferUsage::Vertex:	bufferDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;	break;
	case GpuBufferUsage::Index:		bufferDesc.BindFlags = D3D11_BIND_INDEX_BUFFER;		break;
	case GpuBufferUsage::Constant:	bufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;	break;
	}

	switch ( access )
	{
	case GpuBufferAccess::Immutable:
		bufferDesc.Usage = D3D11_USAGE_IMMUTABLE;
		bufferDesc.CPUAccessFlags = 0;
		break;
	case GpuBufferAccess::Default:
		bufferDesc.Usage = D3D11_USAGE_DEFAULT;
		bufferDesc.CPUAccessFlags = 0;
		break;
	case GpuBufferAccess::DynamicWrite:
		bufferDesc.Usage = D3D11_USAGE_DYNAMIC;
		bufferDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		break;
	}

	D3D11_SUBRESOURCE_DATA subData;
	subData.pSysMem = initData;
	subData.SysMemPitch = 0;
	subData.SysMemSlicePitch = 0;

	BufferEntry entry;
	entry.byteSize = byteSize;
	entry.access = access;

	HRESULT hr = device->CreateBuffer(&bufferDesc, (initData != nullptr) ? &subData : nullptr, &entry.buffer);
	if ( FAILED(hr) )
	{
		logFailure("CreateBuffer", hr);
		return GpuBufferHandle();
	}

	GpuBufferHandle handle;
	handle.id = newId();
	buffers.emplace(handle.id, entry);

	return handle;
}

ID3D11Buffer* Dx11Device::findBuffer(GpuBufferHandle buf) const
{
	auto it = buffers.find(buf.id);
	return (it != buffers.end()) ? it->second.buffer : nullptr;
}

void Dx11Device::updateBuffer(GpuBufferHandle buf, const void* data, size_t byteSize)
{
	auto it = buffers.find(buf.id);
	if ( it == buffers.end() || data == nullptr )
		return;

	const BufferEntry& entry = it->second;
	if ( byteSize >= entry.byteSize )
	{
		context->UpdateSubresource(entry.buffer, 0, nullptr, data, 0, 0);
		return;
	}

	// The whole buffer is always uploaded, so never read past a short source
	std::vector<uint8_t> padded(entry.byteSize, 0);
	std::memcpy(padded.data(), data, byteSize);
	context->UpdateSubresource(entry.buffer, 0, nullptr, padded.data(), 0, 0);
}

bool Dx11Device::updateDynamicBuffer(GpuBufferHandle buf, const void* data, size_t byteSize)
{
	auto it = buffers.find(buf.id);
	if ( it == buffers.end() || data == nullptr )
		return false;

	const BufferEntry& entry = it->second;
	if ( entry.access != GpuBufferAccess::DynamicWrite || byteSize > entry.byteSize )
		return false;

	D3D11_MAPPED_SUBRESOURCE resource;
	HRESULT hr = context->Map(entry.buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &resource);
	if ( FAILED(hr) )
	{
		logFailure("Map (dynamic buffer)", hr);
		return false;
	}

	std::memcpy(resource.pData, data, byteSize);
	context->Unmap(entry.buffer, 0);

	return true;
}

void Dx11Device::destroyBuffer(GpuBufferHandle buf)
{
	auto it = buffers.find(buf.id);
	if ( it == buffers.end() )
		return;

	safeRelease(it->second.buffer);
	buffers.erase(it);
}

//////////////////////////////////////////////////////////////////////////
// Textures and samplers
//////////////////////////////////////////////////////////////////////////

GpuTextureHandle Dx11Device::createTexture2D(uint32_t width, uint32_t height, GpuTextureFormat format, const void* initData, uint32_t rowPitch)
{
	if ( device == nullptr )
		return GpuTextureHandle();

	D3D11_TEXTURE2D_DESC desc;
	ZeroMemory(&desc, sizeof(desc));
	desc.Format = toDxgiFormat(format);
	desc.Width = width;
	desc.Height = height;
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.SampleDesc.Count = 1;
	desc.SampleDesc.Quality = 0;
	desc.Usage = (initData != nullptr) ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	desc.CPUAccessFlags = 0;
	desc.MiscFlags = 0;

	D3D11_SUBRESOURCE_DATA subData;
	subData.pSysMem = initData;
	subData.SysMemPitch = rowPitch;
	subData.SysMemSlicePitch = 0;

	ID3D11Texture2D* texture = nullptr;
	HRESULT hr = device->CreateTexture2D(&desc, (initData != nullptr) ? &subData : nullptr, &texture);
	if ( FAILED(hr) )
	{
		logFailure("CreateTexture2D", hr);
		return GpuTextureHandle();
	}

	// The view keeps the texture alive
	ID3D11ShaderResourceView* resourceView = nullptr;
	hr = device->CreateShaderResourceView(texture, nullptr, &resourceView);
	safeRelease(texture);
	if ( FAILED(hr) )
	{
		logFailure("CreateShaderResourceView (2D)", hr);
		return GpuTextureHandle();
	}

	GpuTextureHandle handle;
	handle.id = newId();
	textures.emplace(handle.id, resourceView);

	return handle;
}

GpuTextureHandle Dx11Device::createTexture3D(uint32_t width, uint32_t height, uint32_t depth, GpuTextureFormat format, const void* initData, uint32_t rowPitch, uint32_t slicePitch)
{
	if ( device == nullptr )
		return GpuTextureHandle();

	D3D11_TEXTURE3D_DESC desc;
	ZeroMemory(&desc, sizeof(desc));
	desc.Format = toDxgiFormat(format);
	desc.Width = width;
	desc.Height = height;
	desc.Depth = depth;
	desc.MipLevels = 1;
	desc.Usage = (initData != nullptr) ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	desc.CPUAccessFlags = 0;
	desc.MiscFlags = 0;

	D3D11_SUBRESOURCE_DATA subData;
	subData.pSysMem = initData;
	subData.SysMemPitch = rowPitch;
	subData.SysMemSlicePitch = slicePitch;

	ID3D11Texture3D* texture = nullptr;
	HRESULT hr = device->CreateTexture3D(&desc, (initData != nullptr) ? &subData : nullptr, &texture);
	if ( FAILED(hr) )
	{
		logFailure("CreateTexture3D", hr);
		return GpuTextureHandle();
	}

	// The view keeps the texture alive
	ID3D11ShaderResourceView* resourceView = nullptr;
	hr = device->CreateShaderResourceView(texture, nullptr, &resourceView);
	safeRelease(texture);
	if ( FAILED(hr) )
	{
		logFailure("CreateShaderResourceView (3D)", hr);
		return GpuTextureHandle();
	}

	GpuTextureHandle handle;
	handle.id = newId();
	textures.emplace(handle.id, resourceView);

	return handle;
}

void Dx11Device::destroyTexture(GpuTextureHandle tex)
{
	auto it = textures.find(tex.id);
	if ( it == textures.end() )
		return;

	safeRelease(it->second);
	textures.erase(it);
}

GpuSamplerHandle Dx11Device::createSampler(GpuFilterMode filter)
{
	if ( device == nullptr )
		return GpuSamplerHandle();

	D3D11_SAMPLER_DESC samplerDesc;
	ZeroMemory(&samplerDesc, sizeof(samplerDesc));

	samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
	if ( filter == GpuFilterMode::Linear )
		samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;

	samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_BORDER;
	samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_BORDER;
	samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;

	samplerDesc.BorderColor[0] = 0.0f;
	samplerDesc.BorderColor[1] = 0.0f;
	samplerDesc.BorderColor[2] = 0.0f;
	samplerDesc.BorderColor[3] = 0.0f;

	samplerDesc.MaxAnisotropy = 16;
	samplerDesc.ComparisonFunc = D3D11_COMPARISON_ALWAYS;

	samplerDesc.MinLOD = -D3D11_FLOAT32_MAX;
	samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
	samplerDesc.MipLODBias = 0.0f;

	ID3D11SamplerState* sampler = nullptr;
	HRESULT hr = device->CreateSamplerState(&samplerDesc, &sampler);
	if ( FAILED(hr) )
	{
		logFailure("CreateSamplerState", hr);
		return GpuSamplerHandle();
	}

	GpuSamplerHandle handle;
	handle.id = newId();
	samplers.emplace(handle.id, sampler);

	return handle;
}

void Dx11Device::destroySampler(GpuSamplerHandle smp)
{
	auto it = samplers.find(smp.id);
	if ( it == samplers.end() )
		return;

	safeRelease(it->second);
	samplers.erase(it);
}

//////////////////////////////////////////////////////////////////////////
// Shaders and pipeline states
//////////////////////////////////////////////////////////////////////////

GpuVertexShaderHandle Dx11Device::compileVertexShader(const std::string& source, const std::string& entryPoint, const std::vector<GpuVertexAttribute>& layout, std::string& errorOut)
{
	if ( device == nullptr )
	{
		errorOut = "Device is not initialized";
		return GpuVertexShaderHandle();
	}

	ID3DBlob* shaderBlob = compileShader(source, entryPoint, "vs_4_0", errorOut);
	if ( shaderBlob == nullptr )
		return GpuVertexShaderHandle();

	VertexShaderEntry entry;
	HRESULT hr = device->CreateVertexShader(shaderBlob->GetBufferPointer(), shaderBlob->GetBufferSize(), nullptr, &entry.shader);
	if ( FAILED(hr) )
	{
		errorOut = describeFailure("CreateVertexShader", hr);
		safeRelease(shaderBlob);
		return GpuVertexShaderHandle();
	}

	std::vector<D3D11_INPUT_ELEMENT_DESC> layoutDesc;
	layoutDesc.reserve(layout.size());
	for ( const GpuVertexAttribute& attr : layout )
	{
		D3D11_INPUT_ELEMENT_DESC elem;
		elem.SemanticName = attr.semantic;
		elem.SemanticIndex = attr.semanticIndex;
		elem.Format = toFloatVectorFormat(attr.floatCount);
		elem.InputSlot = 0;
		elem.AlignedByteOffset = attr.byteOffset;
		elem.InputSlotClass = D3D11_INPUT_PER_VERTEX_DATA;
		elem.InstanceDataStepRate = 0;

		layoutDesc.push_back(elem);
	}

	hr = device->CreateInputLayout(layoutDesc.data(), static_cast<UINT>(layoutDesc.size()), shaderBlob->GetBufferPointer(),
		shaderBlob->GetBufferSize(), &entry.layout);
	safeRelease(shaderBlob);
	if ( FAILED(hr) )
	{
		errorOut = describeFailure("CreateInputLayout", hr);
		safeRelease(entry.shader);
		return GpuVertexShaderHandle();
	}

	GpuVertexShaderHandle handle;
	handle.id = newId();
	vertexShaders.emplace(handle.id, entry);

	return handle;
}

void Dx11Device::destroyVertexShader(GpuVertexShaderHandle vs)
{
	auto it = vertexShaders.find(vs.id);
	if ( it == vertexShaders.end() )
		return;

	safeRelease(it->second.shader);
	safeRelease(it->second.layout);
	vertexShaders.erase(it);
}

GpuPixelShaderHandle Dx11Device::compilePixelShader(const std::string& source, const std::string& entryPoint, std::string& errorOut)
{
	if ( device == nullptr )
	{
		errorOut = "Device is not initialized";
		return GpuPixelShaderHandle();
	}

	ID3DBlob* shaderBlob = compileShader(source, entryPoint, "ps_4_0", errorOut);
	if ( shaderBlob == nullptr )
		return GpuPixelShaderHandle();

	ID3D11PixelShader* shader = nullptr;
	HRESULT hr = device->CreatePixelShader(shaderBlob->GetBufferPointer(), shaderBlob->GetBufferSize(), nullptr, &shader);
	safeRelease(shaderBlob);
	if ( FAILED(hr) )
	{
		errorOut = describeFailure("CreatePixelShader", hr);
		return GpuPixelShaderHandle();
	}

	GpuPixelShaderHandle handle;
	handle.id = newId();
	pixelShaders.emplace(handle.id, shader);

	return handle;
}

void Dx11Device::destroyPixelShader(GpuPixelShaderHandle ps)
{
	auto it = pixelShaders.find(ps.id);
	if ( it == pixelShaders.end() )
		return;

	safeRelease(it->second);
	pixelShaders.erase(it);
}

GpuRasterStateHandle Dx11Device::getRasterizerState(bool wireframe, GpuCullMode cullMode)
{
	if ( device == nullptr )
		return GpuRasterStateHandle();

	const uint32_t rasterFlags = ((wireframe ? 1u : 0u) << 2) | static_cast<uint32_t>(cullMode);

	GpuRasterStateHandle handle;

	auto cached = rasterStateCache.find(rasterFlags);
	if ( cached != rasterStateCache.end() )
	{
		handle.id = cached->second;
		return handle;
	}

	D3D11_RASTERIZER_DESC rasterDesc;
	ZeroMemory(&rasterDesc, sizeof(rasterDesc));

	rasterDesc.FillMode = wireframe ? D3D11_FILL_WIREFRAME : D3D11_FILL_SOLID;

	switch ( cullMode )
	{
	case GpuCullMode::None:		rasterDesc.CullMode = D3D11_CULL_NONE;	break;
	case GpuCullMode::Front:	rasterDesc.CullMode = D3D11_CULL_FRONT;	break;
	case GpuCullMode::Back:		rasterDesc.CullMode = D3D11_CULL_BACK;	break;
	}

	rasterDesc.DepthClipEnable = TRUE;
	rasterDesc.FrontCounterClockwise = TRUE;
	rasterDesc.MultisampleEnable = FALSE;

	ID3D11RasterizerState* rasterState = nullptr;
	HRESULT hr = device->CreateRasterizerState(&rasterDesc, &rasterState);
	if ( FAILED(hr) )
	{
		logFailure("CreateRasterizerState", hr);
		return GpuRasterStateHandle();
	}

	handle.id = newId();
	rasterStates.emplace(handle.id, rasterState);
	rasterStateCache.emplace(rasterFlags, handle.id);

	return handle;
}

GpuDepthStateHandle Dx11Device::getDepthStencilState(bool depthTest)
{
	if ( device == nullptr )
		return GpuDepthStateHandle();

	const uint32_t dsFlags = depthTest ? 1u : 0u;

	GpuDepthStateHandle handle;

	auto cached = depthStencilStateCache.find(dsFlags);
	if ( cached != depthStencilStateCache.end() )
	{
		handle.id = cached->second;
		return handle;
	}

	D3D11_DEPTH_STENCIL_DESC descDS;
	ZeroMemory(&descDS, sizeof(descDS));

	// Depth is always written; without the depth test every fragment passes
	descDS.DepthEnable = TRUE;
	descDS.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
	descDS.DepthFunc = depthTest ? D3D11_COMPARISON_LESS_EQUAL : D3D11_COMPARISON_ALWAYS;
	descDS.StencilEnable = FALSE;

	ID3D11DepthStencilState* depthStencilState = nullptr;
	HRESULT hr = device->CreateDepthStencilState(&descDS, &depthStencilState);
	if ( FAILED(hr) )
	{
		logFailure("CreateDepthStencilState", hr);
		return GpuDepthStateHandle();
	}

	handle.id = newId();
	depthStencilStates.emplace(handle.id, depthStencilState);
	depthStencilStateCache.emplace(dsFlags, handle.id);

	return handle;
}

//////////////////////////////////////////////////////////////////////////
// Commands / draw
//////////////////////////////////////////////////////////////////////////

void Dx11Device::setViewport(const GpuViewport& vp)
{
	if ( context == nullptr )
		return;

	D3D11_VIEWPORT viewport;
	viewport.TopLeftX = vp.x;
	viewport.TopLeftY = vp.y;
	viewport.Width = vp.width;
	viewport.Height = vp.height;
	viewport.MinDepth = vp.minDepth;
	viewport.MaxDepth = vp.maxDepth;

	context->RSSetViewports(1, &viewport);
}

void Dx11Device::setRenderTargets(GpuRenderTargetHandle rt, GpuDepthTargetHandle dt)
{
	if ( context == nullptr )
		return;

	ID3D11RenderTargetView* renderTarget = nullptr;
	ID3D11DepthStencilView* depthTarget = nullptr;

	auto rtIt = renderTargets.find(rt.id);
	if ( rtIt != renderTargets.end() )
		renderTarget = rtIt->second.view;

	auto dtIt = depthTargets.find(dt.id);
	if ( dtIt != depthTargets.end() )
		depthTarget = dtIt->second;

	const UINT numRT = (renderTarget != nullptr) ? 1 : 0;
	context->OMSetRenderTargets(numRT, &renderTarget, depthTarget);
}

void Dx11Device::clearRenderTarget(GpuRenderTargetHandle rt, float r, float g, float b, float a)
{
	auto it = renderTargets.find(rt.id);
	if ( it == renderTargets.end() || it->second.view == nullptr )
		return;

	const float color[4] = {r, g, b, a};
	context->ClearRenderTargetView(it->second.view, color);
}

void Dx11Device::clearDepthTarget(GpuDepthTargetHandle dt, float depth)
{
	auto it = depthTargets.find(dt.id);
	if ( it == depthTargets.end() )
		return;

	context->ClearDepthStencilView(it->second, D3D11_CLEAR_DEPTH, depth, 0);
}

void Dx11Device::setVertexShader(GpuVertexShaderHandle vs, GpuBufferHandle vsConstBuffer)
{
	if ( context == nullptr )
		return;

	ID3D11VertexShader* shader = nullptr;
	ID3D11InputLayout* layout = nullptr;

	auto it = vertexShaders.find(vs.id);
	if ( it != vertexShaders.end() )
	{
		shader = it->second.shader;
		layout = it->second.layout;
	}

	ID3D11Buffer* constBuffer = findBuffer(vsConstBuffer);

	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	context->VSSetShader(shader, nullptr, 0);
	context->IASetInputLayout(layout);
	context->VSSetConstantBuffers(vertexConstantSlot, 1, &constBuffer);
}

void Dx11Device::setPixelShader(GpuPixelShaderHandle ps)
{
	if ( context == nullptr )
		return;

	auto it = pixelShaders.find(ps.id);
	context->PSSetShader((it != pixelShaders.end()) ? it->second : nullptr, nullptr, 0);
}

void Dx11Device::setPixelConstantBuffer(GpuBufferHandle psConstBuffer)
{
	if ( context == nullptr )
		return;

	ID3D11Buffer* constBuffer = findBuffer(psConstBuffer);
	context->PSSetConstantBuffers(pixelConstantSlot, 1, &constBuffer);
}

void Dx11Device::setPixelTexturesAndSamplers(uint32_t startSlot, const GpuTextureHandle* textureHandles, const GpuSamplerHandle* samplerHandles, uint32_t count)
{
	if ( context == nullptr || count == 0 )
		return;

	if ( startSlot >= D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT )
		return;

	// Samplers have the fewest slots; nothing can be sampled past them
	if ( count > D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT - startSlot )
		count = D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT - startSlot;

	ID3D11ShaderResourceView* resourceViews[D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT] = {};
	ID3D11SamplerState* samplerStates[D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT] = {};

	for ( uint32_t i = 0; i < count; ++i )
	{
		if ( textureHandles != nullptr )
		{
			auto texIt = textures.find(textureHandles[i].id);
			if ( texIt != textures.end() )
				resourceViews[i] = texIt->second;
		}

		if ( samplerHandles != nullptr )
		{
			auto smpIt = samplers.find(samplerHandles[i].id);
			if ( smpIt != samplers.end() )
				samplerStates[i] = smpIt->second;
		}
	}

	context->PSSetShaderResources(startSlot, count, resourceViews);
	context->PSSetSamplers(startSlot, count, samplerStates);
}

void Dx11Device::setRasterizerState(GpuRasterStateHandle state)
{
	if ( context == nullptr )
		return;

	auto it = rasterStates.find(state.id);
	context->RSSetState((it != rasterStates.end()) ? it->second : nullptr);
}

void Dx11Device::setDepthStencilState(GpuDepthStateHandle state)
{
	if ( context == nullptr )
		return;

	auto it = depthStencilStates.find(state.id);
	context->OMSetDepthStencilState((it != depthStencilStates.end()) ? it->second : nullptr, 0);
}

void Dx11Device::setGeometry(GpuBufferHandle vb, uint32_t stride, GpuBufferHandle ib)
{
	if ( context == nullptr )
		return;

	ID3D11Buffer* vertexBuffer = findBuffer(vb);
	ID3D11Buffer* indexBuffer = findBuffer(ib);

	UINT vertStride = stride;
	UINT offset = 0;

	context->IASetIndexBuffer(indexBuffer, DXGI_FORMAT_R32_UINT, 0);
	context->IASetVertexBuffers(0, 1, &vertexBuffer, &vertStride, &offset);
}

void Dx11Device::drawIndexed(uint32_t indexCount)
{
	if ( context == nullptr )
		return;

	context->DrawIndexed(indexCount, 0, 0);
}

std::unique_ptr<IGpuDevice> createDefaultGpuDevice()
{
	return std::make_unique<Dx11Device>();
}

#endif // _WIN32
