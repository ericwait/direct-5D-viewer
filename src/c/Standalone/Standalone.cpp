// The standalone viewer: a native window showing a demo noise volume.
// Win32 (WinMain) on Windows and Cocoa (main) on macOS.

#include "Global/ViewerContext.h"
#include "Messages/LoadMessages.h"
#include "Messages/ViewMessages.h"

#ifdef _WIN32
#include "WindowContext.h"
#include "MessageProcessor.h"
#include <windows.h>
#elif defined(__APPLE__)
#include "MacWindow.h"
#include <mach-o/dyld.h>
#include <cstdint>
#include <vector>
#endif

#include <random>
#include <string>
#include <filesystem>  // For C++17 and later

unsigned char* createRandomVolume(int numChannels, Vec<size_t> dims)
{
	std::mt19937 mtRNG;
	std::uniform_int_distribution<int> unifDist(0,255);

	unsigned char* pixelVals = new unsigned char[numChannels*dims.product()];
	for ( int c = 0; c < numChannels; ++c )
	{
		for ( int i=0; i < dims.product(); ++i )
		{
			pixelVals[i + c*dims.product()] = unifDist(mtRNG);
		}
	}

	return pixelVals;
}

// Queue up a random volume to render. The returned pixels must outlive the
// viewer's run loop (the texture message only points at them).
unsigned char* queueDemoVolume(ViewerContext& viewer)
{
	const bool columnMajor = false;
	const int numChan = 2;
	const Vec<size_t> dims(128,128,50);
	const Vec<float> physSize = 1.0f * dims;

	unsigned char* pixelVals = createRandomVolume(numChan, dims);

	// Setup demo noise volume
	viewer.msgQueueToDirectX.pushMessage(new MessageInitVolume(1, numChan, dims, physSize, columnMajor));
	viewer.msgQueueToDirectX.pushMessage(new MessageLoadTexture(GraphicObjectTypes::OriginalVolume, pixelVals));
	viewer.msgQueueToDirectX.pushMessage(new MessageUpdateRender());

	return pixelVals;
}

#ifdef _WIN32

std::string getExecutablePath()
{
    char buffer[MAX_PATH];
    GetModuleFileName(NULL, buffer, MAX_PATH);
    
    // Use filesystem library to get the directory from the full path
    std::filesystem::path exePath(buffer);
    return exePath.parent_path().string();  // Return the directory containing the executable
}

int CALLBACK WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow)
{
	// All viewer and window state lives right here on the stack: no globals.
	ViewerContext viewer;
	viewer.updateShaders = true;

	WindowContext winCtx;
	winCtx.viewer = &viewer;
	winCtx.hInstance = hInstance;
	winCtx.rootDir = getExecutablePath();

	unsigned char* pixelVals = queueDemoVolume(viewer);

	SetProcessDPIAware();
	messageLoop(&winCtx);

	// This is sort of a leak, but we can't delete the image data until application close.
	delete[] pixelVals;

	return 0;
}

#elif defined(__APPLE__)

// The directory containing the executable (the Shaders folder sits next to it)
std::string getExecutablePath()
{
	uint32_t size = 0;
	_NSGetExecutablePath(nullptr, &size);

	std::vector<char> buffer(size + 1, '\0');
	if ( _NSGetExecutablePath(buffer.data(), &size) != 0 )
		return std::filesystem::current_path().string();

	std::error_code ec;
	std::filesystem::path exePath = std::filesystem::canonical(buffer.data(), ec);
	if ( ec )
		exePath = buffer.data();

	return exePath.parent_path().string();
}

int main(int, char**)
{
	// All viewer and window state lives right here on the stack: no globals.
	ViewerContext viewer;
	viewer.updateShaders = true;

	unsigned char* pixelVals = queueDemoVolume(viewer);

	// Opens the window and runs until it is closed
	const int result = runMacWindow(viewer, getExecutablePath());

	// The image data has to stay alive until the viewer is done with it.
	delete[] pixelVals;

	return result;
}

#endif
