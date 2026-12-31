////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

// Headless smoke test of the platform's real GPU backend.
//
// Unlike the rest of the suite this draws with the device that
// createDefaultGpuDevice() returns (Direct3D 11 on Windows, Metal on macOS,
// Vulkan on Linux) and the shipped shader sources. There is no window: the
// viewer is given a null native handle, renders into its offscreen targets,
// and the frame is read back and inspected.
//
// A platform without a usable device (NullDevice, or a machine with no GPU
// and no software rasterizer) skips the test rather than failing it.

#include "TestFramework.h"

#include "D3d/Camera.h"
#include "D3d/Material.h"
#include "D3d/MeshPrimitive.h"
#include "D3d/Renderer.h"
#include "D3d/SceneNode.h"
#include "D3d/VolumeInfo.h"
#include "Global/Color.h"
#include "Global/ViewerContext.h"
#include "Messages/LoadData.h"
#include "Messages/MessageHelpers.h"
#include "Rhi/IGpuDevice.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#ifndef D3D_TEST_SHADER_ROOT
#error "D3D_TEST_SHADER_ROOT must name the directory that contains the Shaders folder"
#endif

namespace
{
	const int backgroundLevel = 64;		// 0.25 as an 8-bit channel

	void reportSkip(const std::string& reason)
	{
		std::printf("[  SKIP  ] %s\n", reason.c_str());
		std::fflush(stdout);
	}

	// Errors raised while rendering (shader compile failures, failed resource
	// creation, ...) are queued for the client; none are acceptable here.
	void checkNoViewerErrors(ViewerContext& viewer, const char* stage)
	{
		if ( !viewer.msgQueueToMex.hasError() )
			return;

		for ( const RtnMessage& msg : viewer.msgQueueToMex.flushQueue() )
		{
			if ( msg.command == "error" )
				testfw::reportFailure(__FILE__, __LINE__, std::string("viewer error (") + stage + "): " + msg.message);
		}

		testfw::reportFailure(__FILE__, __LINE__, std::string("the viewer reported errors during: ") + stage);
	}

	// A 2-channel 8-bit volume: a bright block in the middle of channel 0 and a
	// ramp along x in channel 1 (channel-major, x fastest)
	std::vector<unsigned char> makeSyntheticVolume(const Vec<size_t>& dims, int numChannels)
	{
		std::vector<unsigned char> voxels(numChannels * dims.product(), 0);

		for ( size_t z = 0; z < dims.z; ++z )
		{
			for ( size_t y = 0; y < dims.y; ++y )
			{
				for ( size_t x = 0; x < dims.x; ++x )
				{
					const size_t idx = x + dims.x * (y + dims.y * z);

					const bool inBlock = (x >= dims.x/4 && x < 3*dims.x/4) && (y >= dims.y/4 && y < 3*dims.y/4)
						&& (z >= dims.z/4 && z < 3*dims.z/4);
					voxels[idx] = inBlock ? 255 : 96;

					if ( numChannels > 1 )
						voxels[idx + dims.product()] = static_cast<unsigned char>(64 + (191 * x) / (dims.x - 1));
				}
			}
		}

		return voxels;
	}

	struct FrameStats
	{
		size_t nonZeroBytes = 0;
		size_t nonBackground = 0;			// anywhere in the frame
		size_t nonBackgroundCenter = 0;		// in the middle half of the frame
		size_t blueDominant = 0;			// pixels of the (blue) test triangle
	};

	FrameStats inspectFrame(const unsigned char* rgba, const Vec<size_t>& dims)
	{
		FrameStats stats;

		for ( size_t y = 0; y < dims.y; ++y )
		{
			for ( size_t x = 0; x < dims.x; ++x )
			{
				const unsigned char* px = rgba + 4 * (y * dims.x + x);

				for ( int c = 0; c < 4; ++c )
					stats.nonZeroBytes += (px[c] != 0) ? 1 : 0;

				bool background = true;
				for ( int c = 0; c < 3; ++c )
					background = background && (std::abs(int(px[c]) - backgroundLevel) <= 3);

				if ( background )
					continue;

				++stats.nonBackground;

				// Red and blue trade places if a backend returns the wrong channel order
				stats.blueDominant += (int(px[2]) > int(px[0]) + 60 && int(px[2]) > int(px[1]) + 40) ? 1 : 0;

				const bool centered = (x >= dims.x/4 && x < 3*dims.x/4) && (y >= dims.y/4 && y < 3*dims.y/4);
				stats.nonBackgroundCenter += centered ? 1 : 0;
			}
		}

		return stats;
	}
}

TEST_CASE(RenderSmoke, RealDeviceRendersAVolumeAndAPolygonOffscreen)
{
	// Is there a real backend on this machine at all?
	std::unique_ptr<IGpuDevice> device = createDefaultGpuDevice();
	if ( !device )
	{
		reportSkip("this platform has no default GPU device");
		return;
	}

	const std::string backend = device->backendName();
	const std::string shaderExtension = device->shaderExtension();

	std::string deviceError;
	if ( !device->initialize(deviceError) )
	{
		reportSkip("the " + backend + " device is not available here: " + deviceError);
		return;
	}

	std::printf("             backend: %s (%s shaders)\n", backend.c_str(), shaderExtension.c_str());
	std::fflush(stdout);

	// The shipped shaders for this backend must be there to be loaded
	const std::string shaderRoot = D3D_TEST_SHADER_ROOT;
	for ( const char* name : {"Fallback", "StaticColorShader", "TextShader", "ViewAlignedVS", "ViewAlignedVolumePS"} )
	{
		const std::filesystem::path shaderFile = std::filesystem::path(shaderRoot) / "Shaders" / (std::string(name) + shaderExtension);
		if ( !std::filesystem::exists(shaderFile) )
			testfw::reportFailure(__FILE__, __LINE__, "missing shader source: " + shaderFile.string());
	}

	const Vec<int> viewportSize(128, 128, 1);

	ViewerContext viewer;

	// A null window handle: everything renders offscreen
	REQUIRE(viewer.initRenderResources(shaderRoot, viewportSize, nullptr, std::move(device)) == 0);
	checkNoViewerErrors(viewer, "initialization");

	Renderer* renderer = viewer.renderer.get();
	REQUIRE(renderer != nullptr);
	CHECK_EQ(renderer->getBackendName(), backend);

	renderer->setBackgroundColor(Vec<float>(0.25f, 0.25f, 0.25f));

	// Back the camera away so the volume leaves the corners of the square view free
	REQUIRE(viewer.cameraDefaultMesh != nullptr);
	viewer.cameraDefaultMesh->move(Vec<float>(0.0f, 0.0f, -3.0f));

	// A tiny synthetic two-channel volume...
	const int numChannels = 2;
	const Vec<size_t> volumeDims(16, 16, 16);
	std::vector<unsigned char> voxels = makeSyntheticVolume(volumeDims, numChannels);

	REQUIRE(initVolume(viewer, 1, numChannels, volumeDims, Vec<float>(16.0f, 16.0f, 16.0f), false));
	REQUIRE(loadVolumeTexture(viewer, voxels.data(), GraphicObjectTypes::OriginalVolume));
	setObjectTypeVisibility(viewer, GraphicObjectTypes::OriginalVolume, true);

	// ...and a single solid blue triangle, off to one corner where the volume
	// does not cover it. The scene graph owns the node; the mesh and material
	// must not outlive the renderer, so they are handed over entirely.
	{
		const std::vector<Vec<float>> triVerts = {
			Vec<float>(1.4f, 1.4f, 0.0f),
			Vec<float>(2.0f, 1.4f, 0.0f),
			Vec<float>(1.7f, 2.0f, 0.0f)};
		const std::vector<Vec<float>> triNorms(3, Vec<float>(0.0f, 0.0f, -1.0f));
		const std::vector<Vec<unsigned int>> triFaces = {Vec<unsigned int>(0, 1, 2)};

		std::shared_ptr<MeshPrimitive> triMesh = std::make_shared<StaticColorMesh>(renderer, triFaces, triVerts, triNorms, Color(0.1f, 0.4f, 1.0f, 1.0f));
		std::shared_ptr<PolygonMaterial> triMaterial = std::make_shared<PolygonMaterial>(renderer);

		GraphicObjectNode* triNode = new GraphicObjectNode(1, GraphicObjectTypes::Polygons, triMesh, triMaterial);
		renderer->attachToRootScene(triNode, Renderer::Section::Main, 0);
	}

	checkNoViewerErrors(viewer, "scene setup");

	// Capture a frame
	Vec<size_t> dims(0, 0, 0);
	unsigned char* pixels = renderer->captureWindow(dims);
	checkNoViewerErrors(viewer, "capture");

	CHECK_EQ(dims.x, size_t(128));
	CHECK_EQ(dims.y, size_t(128));
	CHECK_EQ(dims.z, size_t(1));

	if ( pixels == nullptr )
	{
		testfw::reportFailure(__FILE__, __LINE__, "captureWindow() returned no pixels");
		return;
	}

	if ( dims.x == 128 && dims.y == 128 )
	{
		const FrameStats stats = inspectFrame(pixels, dims);
		std::printf("             %zu of %zu pixels drawn (%zu in the center, %zu blue)\n", stats.nonBackground, dims.x * dims.y,
			stats.nonBackgroundCenter, stats.blueDominant);
		std::fflush(stdout);

		// Not a blank (all zero) buffer, and not just the cleared background:
		// the volume sits in the middle of the view
		CHECK(stats.nonZeroBytes > 0);
		CHECK(stats.nonBackground > 0);
		CHECK(stats.nonBackgroundCenter > 0);

		// The triangle is there, in its own color
		CHECK(stats.blueDominant >= 20);

		// The clear color made it through as well: the first pixel is a free corner
		CHECK(stats.nonBackground < dims.x * dims.y);
		for ( int c = 0; c < 3; ++c )
			CHECK_NEAR(int(pixels[c]), backgroundLevel, 3);
	}

	delete[] pixels;
	pixels = nullptr;

	// The windowless screen chain draws, "presents" and resizes without a window
	renderer->renderAll(TargetChains::Screen);
	renderer->resizeViewPort(Vec<int>(96, 64, 1), TargetChains::Screen);
	renderer->renderAll(TargetChains::Screen);
	checkNoViewerErrors(viewer, "windowless screen frames");

	// So does the capture chain, at its new size
	renderer->resizeViewPort(Vec<int>(96, 64, 1), TargetChains::Capture);

	Vec<size_t> resizedDims(0, 0, 0);
	unsigned char* resizedPixels = renderer->captureWindow(resizedDims);
	checkNoViewerErrors(viewer, "resized capture");

	CHECK_EQ(resizedDims.x, size_t(96));
	CHECK_EQ(resizedDims.y, size_t(64));
	CHECK_EQ(resizedDims.z, size_t(1));
	CHECK(resizedPixels != nullptr);

	if ( resizedPixels != nullptr && resizedDims.x == 96 && resizedDims.y == 64 )
	{
		const FrameStats stats = inspectFrame(resizedPixels, resizedDims);
		CHECK(stats.nonBackgroundCenter > 0);
		CHECK(stats.nonBackground < resizedDims.x * resizedDims.y);
	}

	delete[] resizedPixels;

	// Tear everything down while the device is still alive
	viewer.shutdownRenderResources();
	CHECK(viewer.renderer == nullptr);
}
