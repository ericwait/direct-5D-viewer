////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#include "Global/ViewerContext.h"
#include "D3d/Renderer.h"
#include "D3d/SceneNode.h"

#include "Initialization.h"
#include "MessageProcessor.h"
#include "WindowContext.h"

namespace
{
const TCHAR szWndClassName[] = TEXT("LEVER 3-D");

HRESULT registerWindowClass(HINSTANCE hInstance, int nCmdShow, WindowContext& winCtx)
{
	ViewerContext& viewer = *winCtx.viewer;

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

			viewer.msgQueueToMex.addMessage("error","Unable to register window class!",errCode);

			return E_FAIL;
		}
	}

	// Create window. The context rides along as the creation parameter so that
	// wndProc can stash it in GWLP_USERDATA on WM_NCCREATE.
	RECT rc = { 0, 0, (LONG)winCtx.windowWidth, (LONG)winCtx.windowHeight };
	AdjustWindowRect( &rc, WS_OVERLAPPEDWINDOW, FALSE );
	winCtx.hwnd = CreateWindow(szWndClassName, "LEVer 3D viewer", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left,
		rc.bottom - rc.top,NULL,NULL,hInstance,&winCtx);

	if( !winCtx.hwnd )
	{
		DWORD errCode = GetLastError();

		viewer.msgQueueToMex.addMessage("error","Unable to create window!",errCode);

		return E_FAIL;
	}

	ShowWindow( winCtx.hwnd, nCmdShow );
	UpdateWindow( winCtx.hwnd );

	return S_OK;
}
} // namespace

HRESULT windowInit(HINSTANCE hInstance, int nCmdShow, WindowContext& winCtx)
{
	if ( winCtx.viewer == nullptr )
		return E_POINTER;

	HRESULT hr = registerWindowClass(hInstance, nCmdShow, winCtx);
	if ( FAILED(hr) )
		return hr;

	// Let D3dLib request a window resize without knowing about HWNDs.
	// winCtx outlives the window (see WindowContext), and windowShutdown clears this.
	winCtx.viewer->onSetWindowSize = [&winCtx](int w, int h) { ClientResize(winCtx.hwnd, w, h); };

	Vec<int> viewportSize(winCtx.windowWidth, winCtx.windowHeight, 1);
	return winCtx.viewer->initRenderResources(winCtx.rootDir, viewportSize, winCtx.hwnd);
}

void windowShutdown(WindowContext& winCtx)
{
	if ( winCtx.viewer != nullptr )
	{
		// The callback captures winCtx and its window; neither is valid past this point
		winCtx.viewer->onSetWindowSize = nullptr;

		// Release the swap chain before the window it presents to goes away
		winCtx.viewer->shutdownRenderResources();
	}

	if ( winCtx.hwnd != NULL )
	{
		// Detach the context first: the WM_DESTROY/WM_NCDESTROY sent below must not use it
		SetWindowLongPtr(winCtx.hwnd, GWLP_USERDATA, 0);
		DestroyWindow(winCtx.hwnd);
		winCtx.hwnd = NULL;
	}

	if ( winCtx.hInstance != NULL )
		UnregisterClass(szWndClassName, winCtx.hInstance);
}
