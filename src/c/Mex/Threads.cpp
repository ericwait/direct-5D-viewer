#include "Global/ErrorMsg.h"
#include "Threads.h"
#include "MessageProcessor.h"
#include "MexSession.h"
#include "ModuleInfo.h"
#include "WindowContext.h"

#include "mex.h"

void startThread(std::string rootDir)
{
	MexSession& session = getMexSession();

	if (session.termEvent == NULL)
	{
		session.termEvent = CreateEvent(NULL, TRUE, FALSE, NULL);
		if (!session.termEvent)
			mexErrMsgTxt("Could not create thread-monitor event");
	}

	if (session.messageLoopHandle == NULL)
	{
		// No render thread is running, so the previous window state (if any) is
		// unreferenced. Start every viewer window from a clean slate.
		session.windowCtx = std::make_unique<WindowContext>();
		session.windowCtx->viewer = session.viewer.get();
		session.windowCtx->hInstance = ModuleInfo::getInstance();
		session.windowCtx->termEvent = session.termEvent;
		session.windowCtx->rootDir = rootDir;

		// The session owns the window context and outlives the thread
		session.messageLoopHandle = CreateThread(NULL, 0, messageLoop, (LPVOID)(session.windowCtx.get()), 0, &session.threadID);
		if (!session.messageLoopHandle)
		{
			mexErrMsgTxt("Could not create thread");
		}

		while (!session.viewer->rendererInit.load())
		{
			if (WaitForSingleObject(session.messageLoopHandle, 20) == WAIT_OBJECT_0)
				break;
		}

		if (!checkRenderThread())
			sendErrMessage(*session.viewer, "Failed to initialize the renderer thread!");
	}
}

bool checkRenderThread()
{
	MexSession& session = getMexSession();

	DWORD waitTerm = WaitForSingleObject(session.messageLoopHandle, 0);
	if (waitTerm == WAIT_OBJECT_0)
	{
		CloseHandle(session.messageLoopHandle);
		CloseHandle(session.termEvent);
		session.messageLoopHandle = NULL;
		session.termEvent = NULL;
		session.viewer->rendererInit = false;

		return false;
	}

	return true;
}

void termThread()
{
	MexSession& session = getMexSession();

	if (session.termEvent != NULL)
	{
		// Send thread a termination event
		SetEvent(session.termEvent);
		PostThreadMessage(session.threadID, WM_QUIT, (WPARAM)0, (LPARAM)0);
	}

	if (session.messageLoopHandle != NULL)
	{
		// Resume the thread in case it's suspended
		ResumeThread(session.messageLoopHandle);

		// Wait for thread termination/force termination if it times out
		DWORD waitTerm = WaitForSingleObject(session.messageLoopHandle, 300000);
		if (waitTerm == WAIT_TIMEOUT)
			TerminateThread(session.messageLoopHandle, -1000);

		CloseHandle(session.messageLoopHandle);
	}
	if (session.termEvent != NULL)
		CloseHandle(session.termEvent);

	session.messageLoopHandle = NULL;
	session.termEvent = NULL;
	session.viewer->rendererInit = false;
}

void cleanUp()
{
	try
	{
		termThread();
	}
	catch (const std::exception& e)
	{
		mexErrMsgTxt(e.what());
	}
	catch (const std::string& e)
	{
		mexErrMsgTxt(e.c_str());
	}
	catch (...)
	{
		mexErrMsgTxt("Caught an unknown error!");
	}
}
