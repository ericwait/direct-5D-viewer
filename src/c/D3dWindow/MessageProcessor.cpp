////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#include "MessageProcessor.h"
#include "Initialization.h"
#include "WindowContext.h"
#include "Global/ViewerContext.h"
#include "Global/Defines.h"
#include "D3d/Camera.h"
#include "D3d/EigenHelpers.h"
#include "D3d/Renderer.h"
#include "D3d/SceneNode.h"
#include "Global/ErrorMsg.h"
#include "Global/WidgetData.h"
#include "Messages/LoadData.h"
#include "Messages/LoadMessages.h"
#include "Messages/MessageHelpers.h"

#include <chrono>
#include <memory>
#include <thread>

const float numAngles = 720.0f;

const Eigen::Matrix4f ROT_X = rotationY(-kTwoPi / numAngles);

void ClientResize(HWND hWnd, int nWidth, int nHeight)
{
	RECT rcClient, rcWind;
	POINT ptDiff;
	GetClientRect(hWnd, &rcClient);
	GetWindowRect(hWnd, &rcWind);
	ptDiff.x = (rcWind.right-rcWind.left)-rcClient.right;
	ptDiff.y = (rcWind.bottom-rcWind.top)-rcClient.bottom;
	MoveWindow(hWnd, rcWind.left, rcWind.top, nWidth+ptDiff.x, nHeight+ptDiff.y, TRUE);
}

LRESULT CALLBACK wndProc(HWND hWnd,UINT message,WPARAM wParam,LPARAM lParam)
{
	// The WindowContext is handed to CreateWindow and parked in the window's user data
	if(message==WM_NCCREATE)
	{
		const CREATESTRUCT* createInfo = reinterpret_cast<CREATESTRUCT*>(lParam);
		SetWindowLongPtr(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(createInfo->lpCreateParams));
	}

	if(message==WM_DESTROY)
		PostQuitMessage(0);

	// Messages can arrive before WM_NCCREATE (e.g. WM_GETMINMAXINFO), after the
	// context has been detached, or while the renderer does not exist yet/anymore.
	// None of those have any viewer state to act on.
	WindowContext* winCtx = reinterpret_cast<WindowContext*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
	if(winCtx == nullptr || winCtx->viewer == nullptr)
		return DefWindowProc(hWnd, message, wParam, lParam);

	ViewerContext& viewer = *winCtx->viewer;
	Renderer* renderer = viewer.renderer.get();
	Camera* camera = viewer.cameraDefaultMesh.get();
	if(renderer == nullptr || camera == nullptr)
		return DefWindowProc(hWnd, message, wParam, lParam);

	// Per-window interaction state
	bool& leftButtonDown = winCtx->leftButtonDown;
	bool& shiftDown = winCtx->shiftDown;
	bool& ctrlDown = winCtx->ctrlDown;
	bool& altDown = winCtx->altDown;
	int& previousMouseX = winCtx->previousMouseX;
	int& previousMouseY = winCtx->previousMouseY;
	Eigen::Matrix4f& previousWorldRotation = winCtx->previousWorldRotation;
	float& previousPeel = winCtx->previousPeel;
	bool& minimized = winCtx->minimized;
	bool& hullsOn = winCtx->hullsOn;
	bool& widgetOn = winCtx->widgetOn;

	// Current mouse position
	int iMouseX = (short)LOWORD(lParam);
	int iMouseY = (short)HIWORD(lParam);

	Vec<int> viewSize;

	float alpha = (altDown) ? (0.1f) : (1.0f);

	float wheelTicks = 0.0f;

	int index;
	Vec<float> pnt;
	Vec<float> direction;

	switch(message)
	{
	case WM_NULL:
		break;
	case WM_CREATE:
		break;
	case WM_MOVE:
		break;
	case WM_SIZE:
		if(wParam == SIZE_MINIMIZED)
		{
			renderer->setRendering(false);
			minimized = true;
			break;
		}
		else if(wParam == SIZE_MAXIMIZED || (wParam == SIZE_RESTORED && minimized))
		{
			renderer->setRendering(true);
			minimized = false;
		}

		viewSize = Vec<int>(LOWORD(lParam), HIWORD(lParam), 1);
		renderer->resizeViewPort(viewSize);
		renderer->forceUpdate();
		break;
	case WM_MOUSEWHEEL:
		wheelTicks = ((float)GET_WHEEL_DELTA_WPARAM(wParam)) / WHEEL_DELTA;
		if(shiftDown && ctrlDown)
		{
			float nearZ = camera->getNearZ();
			nearZ += 0.05f * alpha * wheelTicks;

			camera->setNearZ(nearZ);
		}
		else if (ctrlDown)
		{
			float frontClipPos = renderer->FrontClipPos();
			frontClipPos += 0.01f * alpha * wheelTicks;

			renderer->FrontClipPos(frontClipPos);
		}
		else if (shiftDown)
		{
			float backClipPos = renderer->BackClipPos();
			backClipPos += 0.01f * alpha * wheelTicks;

			renderer->BackClipPos(backClipPos);
		}
		else
		{
			camera->move(Vec<float>(0.0f, 0.0f, 0.3f*alpha*wheelTicks));
		}
		renderer->forceUpdate();
		break;
	case WM_MOUSEMOVE:
		if(leftButtonDown)
		{
			Eigen::Matrix4f rotX,rotY;
			const Vec<int>& viewSize = renderer->viewPortSize(TargetChains::Screen);
			if(shiftDown)
				rotX = Eigen::Matrix4f::Identity();
			else
				rotX = rotationY(((float)(iMouseX - previousMouseX) / viewSize.x)*kTwoPi*alpha);

			if(ctrlDown)
				rotY = Eigen::Matrix4f::Identity();
			else
				rotY = rotationX((-(float)(iMouseY - previousMouseY) / viewSize.y)*kTwoPi*alpha);

			// Applied right-to-left: the rotation at mouse-down, then the horizontal and vertical drags
			renderer->setWorldRotation(rotY * rotX * previousWorldRotation);
			renderer->forceUpdate();
		}
		break;
	case WM_LBUTTONDOWN:
		leftButtonDown = true;
		previousMouseX = iMouseX;
		previousMouseY = iMouseY;
		previousWorldRotation = renderer->getRootWorldRotation();
		previousPeel = renderer->getClipChunkPercent();
		if(previousPeel>0.2f)
			renderer->setClipChunkPercent(0.1f);
		break;
	case WM_RBUTTONDOWN:
		camera->getRay(iMouseX,iMouseY,pnt,direction);
		index = renderer->getPolygon(pnt,direction);
		if(ctrlDown)
		{
			viewer.msgQueueToMex.addMessage("cellSelected",index);
		}
		else
		{
			viewer.msgQueueToMex.addMessage("rightClick",index);
		}
		ctrlDown = false;
		renderer->forceUpdate();
		break;
	case WM_LBUTTONUP:
		leftButtonDown = false;
		renderer->setClipChunkPercent(previousPeel);
		renderer->forceUpdate();
		break;
	case WM_KEYDOWN:
		if(VK_LEFT==wParam)
		{
			camera->move(Vec<float>(-0.05f, 0.0f, 0.0f));
			renderer->forceUpdate();
		}
		else if(VK_RIGHT==wParam)
		{
			camera->move(Vec<float>(0.05f, 0.0f, 0.0f));
			renderer->forceUpdate();
		}
		else if(VK_UP==wParam)
		{
			camera->move(Vec<float>(0.0f, -0.05f, 0.0f));
			renderer->forceUpdate();
		}
		else if(VK_DOWN==wParam)
		{
			camera->move(Vec<float>(0.0f, 0.05f, 0.0f));
			renderer->forceUpdate();
		}
		else if(VK_PRIOR==wParam) //Page Up key
		{
			renderer->decrementFrame();
			renderer->forceUpdate();
		}
		else if(VK_NEXT==wParam) //Page Down key
		{
			renderer->incrementFrame();
			renderer->forceUpdate();
		}
		else if(VK_HOME==wParam)
		{
			renderer->setCurrentFrame(0);
			renderer->forceUpdate();
		}
		else if(VK_END==wParam)
		{
			renderer->setCurrentFrame(renderer->getNumberOfFrames() - 1);
			renderer->forceUpdate();
		}
		else if(VK_SPACE==wParam)
		{
			viewer.play = !viewer.play;
			viewer.msgQueueToMex.addMessage("play",viewer.play);
		}
		else if(VK_SHIFT==wParam)
		{
			shiftDown = true;
			viewer.msgQueueToMex.addMessage("keyDown","shift");
		}
		else if(VK_CONTROL==wParam)
		{
			ctrlDown = true;
			viewer.msgQueueToMex.addMessage("keyDown","ctrl");
		}
		else if(VK_MENU == wParam)
		{
			altDown = true;
			viewer.msgQueueToMex.addMessage("keyDown","alt");
		}
		else if('B' == wParam)
		{
			if(ctrlDown)
				renderer->togglescaleText();
			else
				renderer->togglescaleBar();

			renderer->forceUpdate();
		}
		else if('C' == wParam)
		{
			renderer->FrontClipPos(-Renderer::cornerVolumeDist);
			renderer->BackClipPos(Renderer::cornerVolumeDist);
			camera->resetCamera();
			renderer->forceUpdate();
		}
		else if('F' == wParam)
		{
			if(ctrlDown && !altDown)
				renderer->togglefps();
			else if(ctrlDown && altDown)
				renderer->togglestats();
			else
				renderer->toggleFrameNum();

			renderer->forceUpdate();
		}
		else if('H' == wParam)
		{
			hullsOn = !hullsOn;
			viewer.msgQueueToMex.addMessage("togglePolygons",double(hullsOn));

			for ( auto& it : renderer->allSceneObjects(GraphicObjectTypes::Polygons) )
			{
				it.second->setRenderable(hullsOn);
			}

			renderer->forceUpdate();
		}
		else if('L' == wParam)
		{
			renderer->toggleLabels();
			viewer.msgQueueToMex.addMessage("toggleLabels",0.0);
			renderer->forceUpdate();
		}
		else if('P' == wParam)
		{
			if(ctrlDown)
			{
				renderer->captureWindow(NULL);
				renderer->forceUpdate();
			}
		}
		else if('R' == wParam)
		{
			renderer->resetRootWorldTransform();
			renderer->forceUpdate();
		}
		else if('S' == wParam)
		{
			viewer.rotate = !viewer.rotate;
			viewer.msgQueueToMex.addMessage("rotate",viewer.rotate);
		}
		else if('W' == wParam)
		{
			widgetOn = !widgetOn;
			setObjectTypeVisibility(viewer, GraphicObjectTypes::Widget, widgetOn);

			renderer->forceUpdate();
		}
		else if('X' == wParam)
		{
			viewer.msgQueueToMex.addMessage("centerSelectedPolygon",1.0);
			renderer->forceUpdate();
		}
		else if('1' == wParam || VK_NUMPAD1 == wParam)
		{
			if(shiftDown && ctrlDown && !altDown)
			{
				// make window size appropriate for a 1080p movie
				ClientResize(hWnd, 1920, 1080);
			}
			else if(ctrlDown && altDown && !shiftDown)
			{
				// make window size appropriate for a 4k movie (UHD = 3840 x 2160)
				ClientResize(hWnd, 3840, 2160);
			}
			else
			{
				viewer.msgQueueToMex.addMessage("keyDown","number",1.0);
			}
		}
		else if('2' == wParam || VK_NUMPAD2 == wParam)
		{
			if(shiftDown && ctrlDown && !altDown)
			{
				// make window size appropriate for a two panel 1080p movie
				ClientResize(hWnd, 1920/2, 1080);
			}
			else if(ctrlDown && altDown && !shiftDown)
			{
				// make window size appropriate for a two panel 4k movie (UHD = 3840 x 2160)
				ClientResize(hWnd, 3840/2, 2160);
			}
			else
			{
				viewer.msgQueueToMex.addMessage("keyDown","number",2.0);
			}
		}
		else if('3' == wParam || VK_NUMPAD3 == wParam)
		{
			if(shiftDown && ctrlDown && !altDown)
			{
				// make window size appropriate for a three panel 1080p movie
				ClientResize(hWnd, 1920/3, 1080);
			}
			else if(ctrlDown && altDown && !shiftDown)
			{
				// make window size appropriate for a three panel 4k movie (UHD = 3840 x 2160)
				ClientResize(hWnd, 3840/3, 2160);
			}
			else
			{
				viewer.msgQueueToMex.addMessage("keyDown","number",3.0);
			}
		}
		else if('4' == wParam || VK_NUMPAD4 == wParam)
		{
			if(shiftDown && ctrlDown && !altDown)
			{
				// make window size appropriate for a four panel 1080p movie
				ClientResize(hWnd, 1920/2, 1080/2);
			}
			else if(ctrlDown && altDown && !shiftDown)
			{
				// make window size appropriate for a four panel 4k movie (UHD = 3840 x 2160)
				ClientResize(hWnd, 3840/2, 2160/2);
			}
			else
			{
				viewer.msgQueueToMex.addMessage("keyDown","number",4.0);
			}
		}
		else if('5' == wParam || VK_NUMPAD5 == wParam)
		{
			viewer.msgQueueToMex.addMessage("keyDown","number",5.0);
		}
		else if('6' == wParam || VK_NUMPAD6 == wParam)
		{
			viewer.msgQueueToMex.addMessage("keyDown","number",6.0);
		}
		else if('7' == wParam || VK_NUMPAD7 == wParam)
		{
			viewer.msgQueueToMex.addMessage("keyDown","number",7.0);
		}
		else if('8' == wParam || VK_NUMPAD8 == wParam)
		{
			viewer.msgQueueToMex.addMessage("keyDown","number",8.0);
		}
		else if('9' == wParam || VK_NUMPAD9 == wParam)
		{
			viewer.msgQueueToMex.addMessage("keyDown","number",9.0);
		}
		else if('0' == wParam || VK_NUMPAD0 == wParam)
		{
			viewer.msgQueueToMex.addMessage("keyDown","number",0.0);
		}
		break;
	case WM_SYSKEYDOWN:
		if(VK_MENU==wParam)
		{
			altDown = true;
			viewer.msgQueueToMex.addMessage("keyDown", "alt");
		}
		break;
	case WM_KEYUP:
		if(VK_SHIFT==wParam)
		{
			shiftDown = false;
			viewer.msgQueueToMex.addMessage("keyUp","shift");
		}
		else if(VK_CONTROL==wParam)
		{
			ctrlDown = false;
			viewer.msgQueueToMex.addMessage("keyUp","ctrl");
		}
		else if(VK_MENU==wParam)
		{
			altDown = false;
			viewer.msgQueueToMex.addMessage("keyUp","alt");
		}
		break;
	case WM_SYSKEYUP:
		if(VK_MENU==wParam)
		{
			altDown = false;
			viewer.msgQueueToMex.addMessage("keyUp", "alt");
		}
		break;

	}

	return DefWindowProc(hWnd,message,wParam,lParam);
}

namespace
{
void updateTime(WindowContext& winCtx)
{
	using Clock = std::chrono::steady_clock;

	ViewerContext& viewer = *winCtx.viewer;
	Renderer* renderer = viewer.renderer.get();

	auto now = Clock::now();

	if ( !winCtx.timersInitialized )
	{
		winCtx.lastTimeUpdate = now;
		winCtx.lastRotateUpdate = now;
		winCtx.lastShaderUpdate = now;
		winCtx.timersInitialized = true;
	}

	if ( viewer.play )
	{
		float timeFromLast = std::chrono::duration<float>(now - winCtx.lastTimeUpdate).count();
		if ( timeFromLast > 1.0f/viewer.framesPerSec )
		{
			winCtx.lastTimeUpdate = now;

			renderer->incrementFrame();

			renderer->forceUpdate();
		}
	}

	if ( viewer.rotate )
	{
		float timeFromLast = std::chrono::duration<float>(now - winCtx.lastRotateUpdate).count();
		if ( timeFromLast > 2.5f/numAngles )
		{
			winCtx.lastRotateUpdate = now;

			const Eigen::Matrix4f previousWorldRotation = renderer->getRootWorldRotation();
			renderer->setWorldRotation(ROT_X * previousWorldRotation);

			renderer->forceUpdate();
		}
	}

	if ( viewer.updateShaders )
	{
		float shaderUpdateElapsed = std::chrono::duration<float>(now - winCtx.lastShaderUpdate).count();
		if ( shaderUpdateElapsed > 1.0f )
		{
			winCtx.lastShaderUpdate = now;

			bool update = renderer->updateRegisteredShaders();
			if ( update )
				renderer->forceUpdate();
		}
	}
}

void updateCapture(WindowContext& winCtx)
{
	ViewerContext& viewer = *winCtx.viewer;

	if ( !viewer.capture )
		return;

	viewer.renderer->captureWindow(NULL);

	if ( !viewer.rotate )
		return;

	++winCtx.curAngle;
	if ( winCtx.curAngle == numAngles )
	{
		viewer.capture = false;
		viewer.rotate = false;
		winCtx.curAngle = 0;
	}
}
} // namespace

namespace
{
	// Win32 auto-reset event the render loop sleeps on.
	struct WakeEvent
	{
		WakeEvent() : handle(CreateEvent(NULL, FALSE, FALSE, NULL)) {}
		~WakeEvent() { if ( handle != NULL ) CloseHandle(handle); }

		WakeEvent(const WakeEvent&) = delete;
		WakeEvent& operator=(const WakeEvent&) = delete;

		HANDLE handle;
	};

	// Scope guard tying the queue's wake callback to the event's lifetime: on
	// every exit path (including exceptions) the callback is unregistered
	// first and only then is the event handle closed.
	//
	// The queue invokes a copy of the callback outside its lock, so a producer
	// thread can still be inside the callback just after it is unregistered.
	// The callback therefore shares ownership of the event, which keeps the
	// handle open until that last in-flight call has returned.
	class WakeCallbackGuard
	{
	public:
		explicit WakeCallbackGuard(MessageQueue& queue)
			: queue(queue), wakeEvent(std::make_shared<WakeEvent>())
		{
			if ( wakeEvent->handle != NULL )
			{
				std::shared_ptr<WakeEvent> shared = wakeEvent;
				queue.setWakeCallback([shared]() { SetEvent(shared->handle); });
			}
		}

		~WakeCallbackGuard()
		{
			queue.setWakeCallback(nullptr);
			// wakeEvent is released (CloseHandle) after this body, as a member
		}

		WakeCallbackGuard(const WakeCallbackGuard&) = delete;
		WakeCallbackGuard& operator=(const WakeCallbackGuard&) = delete;

		HANDLE handle() const { return wakeEvent->handle; }

	private:
		MessageQueue& queue;
		std::shared_ptr<WakeEvent> wakeEvent;
	};
}

// lpParam is a WindowContext* (non-owning). The caller keeps it, and the
// ViewerContext it points at, alive until this function returns.
DWORD WINAPI messageLoop(LPVOID lpParam)
{
	WindowContext* winCtxPtr = static_cast<WindowContext*>(lpParam);
	if ( winCtxPtr == nullptr || winCtxPtr->viewer == nullptr )
		return (DWORD)-1;

	WindowContext& winCtx = *winCtxPtr;
	ViewerContext& viewer = *winCtx.viewer;

	HRESULT hr = E_FAIL;
	try
	{
		hr = windowInit(winCtx.hInstance,true,winCtx);
		if ( hr == S_OK )
		{
			attachWidget(viewer, arrowFaces, numArrowFaces/3, arrowVerts, numArrowVerts/3, arrowNorms, numArrowNorms/3,
						sphereFaces, numSphereFaces/3, sphereVerts, numSphereVerts/3, sphereNorms, numSphereNorms/3);
		}
	}
	catch(const std::exception& e)
	{
		hr = E_FAIL;
		sendErrMessage(viewer, e.what());
	}
	catch(const std::string& e)
	{
		hr = E_FAIL;
		sendErrMessage(viewer, e);
	}
	catch(...)
	{
		hr = E_FAIL;
		sendErrMessage(viewer, "Caught an unknown error!");
	}

	MSG msg ={0};

	if(hr==S_OK)
	{
		Renderer* renderer = viewer.renderer.get();
		const HANDLE termEvent = winCtx.termEvent;

		// The queue itself is portable; this thread supplies the Win32 event it
		// sleeps on. Registered before open() so no wake-up can be missed, and
		// unregistered by the guard before the handle is closed.
		WakeCallbackGuard wakeGuard(viewer.msgQueueToDirectX);
		const HANDLE wakeEvent = wakeGuard.handle();

		viewer.msgQueueToDirectX.open();
		viewer.rendererInit = true;

		DWORD termWait = (termEvent != NULL) ? WaitForSingleObject(termEvent, 0) : WAIT_TIMEOUT;

		try
		{
			// DirectX thread
			while(termWait != WAIT_OBJECT_0 && SUCCEEDED(hr))
			{
				while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE))
				{
					if (msg.message == WM_QUIT)
					{
						hr = S_FALSE;
						break;
					}
					TranslateMessage(&msg);
					DispatchMessage(&msg);
				}

				if (hr == S_FALSE)
					break;

				// Check messages from the MEX thread
				hr = checkMessage(viewer);
				if ( FAILED(hr) || hr == S_FALSE )
					break;

				// Update any time-related parts of renderer
				updateTime(winCtx);
				updateCapture(winCtx);

				// This function checks if renderer needs update then calls renderall()
				renderer->renderUpdate();

				termWait = (termEvent != NULL) ? WaitForSingleObject(termEvent, 0) : WAIT_TIMEOUT;
				if (termWait == WAIT_OBJECT_0)
					break;

				// Avoid spinning a CPU core at 100% when idle
				if (!viewer.play && !viewer.rotate && !viewer.capture && !renderer->needsUpdate() && viewer.msgQueueToDirectX.getNumMessages() == 0)
				{
					HANDLE waitHandles[2];
					DWORD handleCount = 0;
					if (termEvent != NULL)
						waitHandles[handleCount++] = termEvent;
					if (wakeEvent != NULL)
						waitHandles[handleCount++] = wakeEvent;

					DWORD timeoutMs = viewer.updateShaders ? 250 : INFINITE;
					// Without a wake event new queue messages can only be found by polling
					if (wakeEvent == NULL)
						timeoutMs = 10;
					MsgWaitForMultipleObjects(handleCount, waitHandles, FALSE, timeoutMs, QS_ALLINPUT);
					termWait = (termEvent != NULL) ? WaitForSingleObject(termEvent, 0) : WAIT_TIMEOUT;
				}
				else if ((viewer.play || viewer.rotate) && !viewer.capture && !renderer->needsUpdate() && viewer.msgQueueToDirectX.getNumMessages() == 0)
				{
					Sleep(1);
				}
			}
		}
		catch(const std::exception& e)
		{
			sendErrMessage(viewer, e.what());
		}
		catch(const std::string& e)
		{
			sendErrMessage(viewer, e);
		}
		catch(...)
		{
			sendErrMessage(viewer, "Caught an unknown error!");
		}

		renderer->setRendering(false);
		viewer.msgQueueToDirectX.close();

		std::this_thread::sleep_for(std::chrono::milliseconds(1000));

		// TODO: Just let this cleanup in the renderer destructor?
		for ( int i = 0; i < GraphicObjectTypes::NumGO; ++i )
		{
			renderer->removeSceneObjects((GraphicObjectTypes)i);
		}
	}
	else
	{
		sendHrErrMessage(viewer, hr);
	}

	try
	{
		// Releases the renderer, cameras and polygon roots (shutdownRenderResources),
		// then destroys the window and unregisters its class
		windowShutdown(winCtx);

		viewer.msgQueueToMex.addMessage("loadDone", 0);
		viewer.msgQueueToMex.addMessage("close",1.0);
	}
	catch(const std::exception& e)
	{
		sendErrMessage(viewer, e.what());
	}
	catch(const std::string& e)
	{
		sendErrMessage(viewer, e);
	}
	catch(...)
	{
		sendErrMessage(viewer, "Caught an unknown error!");
	}

	return ((int)msg.wParam);
}

HRESULT checkMessage(ViewerContext& viewer)
{
	if ( viewer.msgQueueToDirectX.getNumMessages() == 0 )
		return S_OK;

	bool success = viewer.msgQueueToDirectX.processNext(viewer);

	return ((success) ? (S_OK) : (S_FALSE));
}
