////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#include "Rhi/NullDevice.h"

namespace
{
	const char* const noBackendMessage = "No GPU backend is available on this platform yet";
}

bool NullDevice::initialize(std::string& errorOut)
{
	errorOut = noBackendMessage;
	return false;
}

GpuVertexShaderHandle NullDevice::compileVertexShader(const std::string&, const std::string&, const std::vector<GpuVertexAttribute>&, std::string& errorOut)
{
	errorOut = noBackendMessage;
	return GpuVertexShaderHandle();
}

GpuPixelShaderHandle NullDevice::compilePixelShader(const std::string&, const std::string&, std::string& errorOut)
{
	errorOut = noBackendMessage;
	return GpuPixelShaderHandle();
}

// The platform default wherever no real backend is compiled in (see the
// backend selection in D3dLib's CMakeLists.txt)
std::unique_ptr<IGpuDevice> createDefaultGpuDevice()
{
	return std::make_unique<NullDevice>();
}
