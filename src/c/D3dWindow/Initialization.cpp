////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#include "Global/Globals.h"
#include "D3d/Renderer.h"
#include "D3d/SceneNode.h"

#include "Initialization.h"
#include "MessageProcessor.h"

#include "D3d/RenderInit.h"

HWND gWindowHandle = NULL;
const TCHAR szWndClassName[] = TEXT("LEVER 3-D");

const unsigned int initWindowHeight = 720;
const unsigned int initWindowWidth = 1280;

std::vector<Vec<unsigned int>> gFacesDebug;
std::vector<Vec<float>> gVertsDebug;
std::vector<Vec<float>> gNormsDebug;

HRESULT registerWindowClass(HINSTANCE hInstance, int nCmdShow)
{
	WNDCLASSEX wcx;

	wcx.cbSize = sizeof(WNDCLASSEX);

	if ( !GetClassInfoEx(hInstance, szWndClassName, &wcx) )
	{
		wcx.style			= CS_HREDRAW | CS_VREDRAW;
		wcx.lpfnWndProc		= wndProc;
		wcx.cbClsExtra		= 0;
		wcx.cbWndExtra		= 0;
		wcx.hInstance		= hInstance;
		wcx.hIcon			= LoadIcon(hInstance, IDI_APPLICATION);
		wcx.hCursor			= LoadCursor(NULL, IDC_ARROW);
		//wcx.hCursor			= LoadCursor(hInstance, NULL);
		wcx.hbrBackground	= (HBRUSH)(COLOR_WINDOW+1);
		wcx.lpszMenuName	= NULL;
		wcx.lpszClassName	= szWndClassName;
		wcx.hIconSm			= NULL;

		if ( !RegisterClassEx( &wcx ) )
		{
			DWORD errCode = GetLastError();

			gMsgQueueToMex.addMessage("error","Unable to register window class!",errCode);

			return E_FAIL;
		}
	}

	// Create window
	RECT rc = { 0, 0, initWindowWidth, initWindowHeight};
	AdjustWindowRect( &rc, WS_OVERLAPPEDWINDOW, FALSE );
	gWindowHandle = CreateWindow(szWndClassName, "LEVer 3D viewer", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left,
		rc.bottom - rc.top,NULL,NULL,hInstance,NULL);

	if( !gWindowHandle )
	{
		DWORD errCode = GetLastError();
		
		gMsgQueueToMex.addMessage("error","Unable to register window class!",errCode);

		return E_FAIL;
	}
	//SetCapture( gWindowHandle );

	ShowWindow( gWindowHandle, nCmdShow );
	UpdateWindow(gWindowHandle);

	return S_OK;
}

HRESULT windowInit(HINSTANCE hInstance,int nCmdShow,std::string rootDir)
{
	HRESULT hr = registerWindowClass(hInstance,nCmdShow);
	if ( FAILED(hr) )
		return hr;

	Vec<int> viewportSize(initWindowWidth,initWindowHeight,1);
	return createRenderResources(rootDir, viewportSize, gWindowHandle);
}