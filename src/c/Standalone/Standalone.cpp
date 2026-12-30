#include "Global/ViewerContext.h"
#include "WindowContext.h"
#include "MessageProcessor.h"
#include "Messages/LoadMessages.h"
#include "Messages/ViewMessages.h"

#include <random>
#include <windows.h>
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

	// Queue up a random volume to render
	const bool columnMajor = false;
	const int numChan = 2;
	const Vec<size_t> dims(128,128,50);
	const Vec<float> physSize = 1.0f * dims;

	unsigned char* pixelVals = createRandomVolume(numChan, dims);

	// Setup demo noise volume
	viewer.msgQueueToDirectX.pushMessage(new MessageInitVolume(1, numChan, dims, physSize, columnMajor));
	viewer.msgQueueToDirectX.pushMessage(new MessageLoadTexture(GraphicObjectTypes::OriginalVolume, pixelVals));
	viewer.msgQueueToDirectX.pushMessage(new MessageUpdateRender());

	SetProcessDPIAware();
	messageLoop(&winCtx);

	// This is sort of a leak, but we can't delete the image data until application close.
	delete[] pixelVals;

	return 0;
}
