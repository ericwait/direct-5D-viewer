////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

// Cocoa counterpart of Initialization.cpp / MessageProcessor.cpp: an NSWindow
// whose content view is backed by a CAMetalLayer, the mouse and keyboard
// handling of the viewer, and the loop that drives the renderer.
//
// Everything runs on the main thread: AppKit events, the viewer's command
// queue and rendering. Compiled as Objective-C++ with ARC (-fobjc-arc).

#include "MacWindow.h"

#ifdef __APPLE__

#import <Cocoa/Cocoa.h>
#import <QuartzCore/CAMetalLayer.h>

#include "Global/ViewerContext.h"
#include "Global/Defines.h"
#include "Global/ErrorMsg.h"
#include "Global/WidgetData.h"
#include "D3d/Camera.h"
#include "D3d/EigenHelpers.h"
#include "D3d/Renderer.h"
#include "D3d/SceneNode.h"
#include "Messages/LoadData.h"
#include "Messages/MessageHelpers.h"

#include <chrono>
#include <cstdio>
#include <exception>
#include <string>

namespace
{
	// A full turn of the spin animation, as in the Win32 window
	const float numAngles = 720.0f;

	// Virtual key codes of the keys that have no character (Carbon's kVK_* values)
	enum MacKeyCode : unsigned short
	{
		KeySpace = 0x31,
		KeyHome = 0x73,
		KeyPageUp = 0x74,
		KeyEnd = 0x77,
		KeyPageDown = 0x79,
		KeyLeft = 0x7B,
		KeyRight = 0x7C,
		KeyDown = 0x7D,
		KeyUp = 0x7E
	};

	// Everything belonging to one viewer window: the viewer it displays and the
	// input / timer state of its run loop (the Cocoa twin of WindowContext).
	struct MacWindowState
	{
		ViewerContext* viewer = nullptr;

		bool running = true;

		// Mouse/keyboard interaction state
		bool leftButtonDown = false;
		bool shiftDown = false;
		bool ctrlDown = false;
		bool altDown = false;
		int previousMouseX = 0;
		int previousMouseY = 0;
		Eigen::Matrix4f previousWorldRotation = Eigen::Matrix4f::Identity();
		float previousPeel = 1.0f;
		bool hullsOn = true;
		bool widgetOn = true;

		// Animation timers and spin-capture progress
		std::chrono::steady_clock::time_point lastTimeUpdate{};
		std::chrono::steady_clock::time_point lastRotateUpdate{};
		std::chrono::steady_clock::time_point lastShaderUpdate{};
		bool timersInitialized = false;
		int curAngle = 0;
	};

	Renderer* rendererOf(MacWindowState* state)
	{
		return (state != nullptr && state->viewer != nullptr) ? state->viewer->renderer.get() : nullptr;
	}

	Camera* cameraOf(MacWindowState* state)
	{
		return (state != nullptr && state->viewer != nullptr) ? state->viewer->cameraDefaultMesh.get() : nullptr;
	}

	void reportError(ViewerContext& viewer, const std::string& message)
	{
		// The standalone viewer has nobody reading the reply queue
		std::fprintf(stderr, "MacWindow: %s\n", message.c_str());
		sendErrMessage(viewer, message);
	}

	void updateTime(MacWindowState& state)
	{
		using Clock = std::chrono::steady_clock;

		ViewerContext& viewer = *state.viewer;
		Renderer* renderer = viewer.renderer.get();

		const auto now = Clock::now();

		if ( !state.timersInitialized )
		{
			state.lastTimeUpdate = now;
			state.lastRotateUpdate = now;
			state.lastShaderUpdate = now;
			state.timersInitialized = true;
		}

		if ( viewer.play )
		{
			const float timeFromLast = std::chrono::duration<float>(now - state.lastTimeUpdate).count();
			if ( timeFromLast > 1.0f/viewer.framesPerSec )
			{
				state.lastTimeUpdate = now;

				renderer->incrementFrame();
				renderer->forceUpdate();
			}
		}

		if ( viewer.rotate )
		{
			const float timeFromLast = std::chrono::duration<float>(now - state.lastRotateUpdate).count();
			if ( timeFromLast > 2.5f/numAngles )
			{
				state.lastRotateUpdate = now;

				const Eigen::Matrix4f previousWorldRotation = renderer->getRootWorldRotation();
				renderer->setWorldRotation(rotationY(-kTwoPi / numAngles) * previousWorldRotation);
				renderer->forceUpdate();
			}
		}

		if ( viewer.updateShaders )
		{
			const float shaderUpdateElapsed = std::chrono::duration<float>(now - state.lastShaderUpdate).count();
			if ( shaderUpdateElapsed > 1.0f )
			{
				state.lastShaderUpdate = now;

				if ( renderer->updateRegisteredShaders() != 0 )
					renderer->forceUpdate();
			}
		}
	}

	void updateCapture(MacWindowState& state)
	{
		ViewerContext& viewer = *state.viewer;

		if ( !viewer.capture )
			return;

		viewer.renderer->captureWindow(NULL);

		if ( !viewer.rotate )
			return;

		++state.curAngle;
		if ( state.curAngle == (int)numAngles )
		{
			viewer.capture = false;
			viewer.rotate = false;
			state.curAngle = 0;
		}
	}

	// Wakes the run loop out of its wait for the next event. Safe from any thread.
	void postWakeEvent()
	{
		@autoreleasepool
		{
			NSEvent* wake = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
				location:NSZeroPoint modifierFlags:0 timestamp:0.0 windowNumber:0 context:nil subtype:0 data1:0 data2:0];
			[NSApp postEvent:wake atStart:NO];
		}
	}
}

//////////////////////////////////////////////////////////////////////////
// The view: a CAMetalLayer, plus mouse and keyboard input
//////////////////////////////////////////////////////////////////////////

@interface D3dMetalView : NSView
// Non-owning; cleared before the state it points at goes away
@property (nonatomic, assign) MacWindowState* state;

// Size of the view in pixels (the renderer's viewport)
- (NSSize)pixelSize;
// Matches the renderer's viewport to the view and redraws
- (void)viewportChanged;
@end

@implementation D3dMetalView

- (instancetype)initWithFrame:(NSRect)frameRect
{
	self = [super initWithFrame:frameRect];
	if ( self != nil )
	{
		_state = nullptr;

		// Layer-hosting: the view's layer is the Metal layer made below
		self.wantsLayer = YES;
		self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawDuringViewResize;
	}

	return self;
}

- (CALayer*)makeBackingLayer
{
	CAMetalLayer* metalLayer = [CAMetalLayer layer];
	metalLayer.opaque = YES;

	return metalLayer;
}

- (BOOL)wantsUpdateLayer
{
	return YES;
}

- (BOOL)isOpaque
{
	return YES;
}

// Top-left origin with y down, like the renderer's pixel coordinates
- (BOOL)isFlipped
{
	return YES;
}

- (BOOL)acceptsFirstResponder
{
	return YES;
}

// A click that brings the window forward also reaches the view
- (BOOL)acceptsFirstMouse:(NSEvent*)event
{
	return YES;
}

- (CGFloat)backingScale
{
	return (self.window != nil) ? self.window.backingScaleFactor : 1.0;
}

- (NSSize)pixelSize
{
	const NSSize backing = [self convertSizeToBacking:self.bounds.size];

	return NSMakeSize(MAX(1.0, floor(backing.width + 0.5)), MAX(1.0, floor(backing.height + 0.5)));
}

- (void)viewportChanged
{
	// Keep the layer's pixels square to the display
	self.layer.contentsScale = [self backingScale];

	Renderer* renderer = rendererOf(self.state);
	if ( renderer == nullptr )
		return;

	const NSSize size = [self pixelSize];
	const Vec<int> viewSize((int)size.width, (int)size.height, 1);

	const Vec<int>& current = renderer->viewPortSize(TargetChains::Screen);
	if ( current.x != viewSize.x || current.y != viewSize.y )
		renderer->resizeViewPort(viewSize);

	// AppKit runs its own event loop while a window is being resized, so the
	// frame has to be drawn from here to follow the drag
	renderer->forceUpdate();
	renderer->renderUpdate();
}

- (void)setFrameSize:(NSSize)newSize
{
	[super setFrameSize:newSize];
	[self viewportChanged];
}

- (void)viewDidChangeBackingProperties
{
	[super viewDidChangeBackingProperties];
	[self viewportChanged];
}

// Mouse position in renderer pixels (origin top-left)
- (NSPoint)pixelLocationOf:(NSEvent*)event
{
	const NSPoint local = [self convertPoint:event.locationInWindow fromView:nil];
	const CGFloat scale = [self backingScale];

	return NSMakePoint(local.x * scale, local.y * scale);
}

// The modifier keys are read from each event so they cannot get stuck when a
// key is released while another window has the focus
- (void)readModifiers:(NSEvent*)event
{
	MacWindowState* state = self.state;
	if ( state == nullptr )
		return;

	const NSEventModifierFlags flags = event.modifierFlags;
	state->shiftDown = (flags & NSEventModifierFlagShift) != 0;
	state->ctrlDown = (flags & NSEventModifierFlagControl) != 0;
	state->altDown = (flags & NSEventModifierFlagOption) != 0;
}

- (void)mouseDown:(NSEvent*)event
{
	MacWindowState* state = self.state;
	Renderer* renderer = rendererOf(state);
	if ( renderer == nullptr )
		return;

	[self readModifiers:event];

	const NSPoint pos = [self pixelLocationOf:event];

	state->leftButtonDown = true;
	state->previousMouseX = (int)pos.x;
	state->previousMouseY = (int)pos.y;
	state->previousWorldRotation = renderer->getRootWorldRotation();
	state->previousPeel = renderer->getClipChunkPercent();
	if ( state->previousPeel > 0.2f )
		renderer->setClipChunkPercent(0.1f);
}

- (void)mouseDragged:(NSEvent*)event
{
	MacWindowState* state = self.state;
	Renderer* renderer = rendererOf(state);
	if ( renderer == nullptr || !state->leftButtonDown )
		return;

	[self readModifiers:event];

	const NSPoint pos = [self pixelLocationOf:event];
	const float alpha = state->altDown ? 0.1f : 1.0f;
	const Vec<int>& viewSize = renderer->viewPortSize(TargetChains::Screen);

	// Shift locks the horizontal drag and control the vertical one
	Eigen::Matrix4f rotX = Eigen::Matrix4f::Identity();
	Eigen::Matrix4f rotY = Eigen::Matrix4f::Identity();

	if ( !state->shiftDown )
		rotX = rotationY((((float)pos.x - state->previousMouseX) / viewSize.x)*kTwoPi*alpha);

	if ( !state->ctrlDown )
		rotY = rotationX((-((float)pos.y - state->previousMouseY) / viewSize.y)*kTwoPi*alpha);

	// Applied right-to-left: the rotation at mouse-down, then the horizontal and vertical drags
	renderer->setWorldRotation(rotY * rotX * state->previousWorldRotation);
	renderer->forceUpdate();
}

- (void)mouseUp:(NSEvent*)event
{
	MacWindowState* state = self.state;
	Renderer* renderer = rendererOf(state);
	if ( renderer == nullptr )
		return;

	if ( state->leftButtonDown )
		renderer->setClipChunkPercent(state->previousPeel);

	state->leftButtonDown = false;
	renderer->forceUpdate();
}

- (void)rightMouseDown:(NSEvent*)event
{
	MacWindowState* state = self.state;
	Renderer* renderer = rendererOf(state);
	Camera* camera = cameraOf(state);
	if ( renderer == nullptr || camera == nullptr )
		return;

	[self readModifiers:event];

	const NSPoint pos = [self pixelLocationOf:event];

	Vec<float> pnt;
	Vec<float> direction;
	camera->getRay((int)pos.x, (int)pos.y, pnt, direction);

	const int index = renderer->getPolygon(pnt, direction);
	state->viewer->msgQueueToMex.addMessage(state->ctrlDown ? "cellSelected" : "rightClick", index);

	renderer->forceUpdate();
}

- (void)scrollWheel:(NSEvent*)event
{
	MacWindowState* state = self.state;
	Renderer* renderer = rendererOf(state);
	Camera* camera = cameraOf(state);
	if ( renderer == nullptr || camera == nullptr )
		return;

	[self readModifiers:event];

	// A mouse wheel reports lines, a trackpad reports (many more) pixels
	float wheelTicks = (float)event.scrollingDeltaY;
	if ( event.hasPreciseScrollingDeltas )
		wheelTicks /= 10.0f;

	if ( wheelTicks == 0.0f )
		return;

	const float alpha = state->altDown ? 0.1f : 1.0f;

	if ( state->shiftDown && state->ctrlDown )
	{
		camera->setNearZ(camera->getNearZ() + 0.05f * alpha * wheelTicks);
	}
	else if ( state->ctrlDown )
	{
		renderer->FrontClipPos(renderer->FrontClipPos() + 0.01f * alpha * wheelTicks);
	}
	else if ( state->shiftDown )
	{
		renderer->BackClipPos(renderer->BackClipPos() + 0.01f * alpha * wheelTicks);
	}
	else
	{
		camera->move(Vec<float>(0.0f, 0.0f, 0.3f*alpha*wheelTicks));
	}

	renderer->forceUpdate();
}

- (void)flagsChanged:(NSEvent*)event
{
	MacWindowState* state = self.state;
	if ( state == nullptr || state->viewer == nullptr )
		return;

	const bool hadShift = state->shiftDown;
	const bool hadCtrl = state->ctrlDown;
	const bool hadAlt = state->altDown;

	[self readModifiers:event];

	// Clients are told about modifier keys, as they are on Windows
	ReturnQueue& replies = state->viewer->msgQueueToMex;
	if ( hadShift != state->shiftDown )
		replies.addMessage(state->shiftDown ? "keyDown" : "keyUp", "shift");

	if ( hadCtrl != state->ctrlDown )
		replies.addMessage(state->ctrlDown ? "keyDown" : "keyUp", "ctrl");

	if ( hadAlt != state->altDown )
		replies.addMessage(state->altDown ? "keyDown" : "keyUp", "alt");
}

- (void)keyDown:(NSEvent*)event
{
	MacWindowState* state = self.state;
	Renderer* renderer = rendererOf(state);
	Camera* camera = cameraOf(state);
	if ( renderer == nullptr || camera == nullptr )
		return;

	[self readModifiers:event];

	ViewerContext& viewer = *state->viewer;

	// Keys without a character first
	switch ( event.keyCode )
	{
	case KeyLeft:
		camera->move(Vec<float>(-0.05f, 0.0f, 0.0f));
		renderer->forceUpdate();
		return;
	case KeyRight:
		camera->move(Vec<float>(0.05f, 0.0f, 0.0f));
		renderer->forceUpdate();
		return;
	case KeyUp:
		camera->move(Vec<float>(0.0f, -0.05f, 0.0f));
		renderer->forceUpdate();
		return;
	case KeyDown:
		camera->move(Vec<float>(0.0f, 0.05f, 0.0f));
		renderer->forceUpdate();
		return;
	case KeyPageUp:
		renderer->decrementFrame();
		renderer->forceUpdate();
		return;
	case KeyPageDown:
		renderer->incrementFrame();
		renderer->forceUpdate();
		return;
	case KeyHome:
		renderer->setCurrentFrame(0);
		renderer->forceUpdate();
		return;
	case KeyEnd:
		renderer->setCurrentFrame((int)renderer->getNumberOfFrames() - 1);
		renderer->forceUpdate();
		return;
	case KeySpace:
		viewer.play = !viewer.play;
		viewer.msgQueueToMex.addMessage("play", (double)viewer.play);
		return;
	default:
		break;
	}

	NSString* characters = event.charactersIgnoringModifiers.lowercaseString;
	if ( characters.length == 0 )
		return;

	const unichar key = [characters characterAtIndex:0];
	switch ( key )
	{
	case 'b':
		if ( state->ctrlDown )
			renderer->togglescaleText();
		else
			renderer->togglescaleBar();

		renderer->forceUpdate();
		break;
	case 'c':
		renderer->FrontClipPos(-Renderer::cornerVolumeDist);
		renderer->BackClipPos(Renderer::cornerVolumeDist);
		camera->resetCamera();
		renderer->forceUpdate();
		break;
	case 'f':
		if ( state->ctrlDown && !state->altDown )
			renderer->togglefps();
		else if ( state->ctrlDown && state->altDown )
			renderer->togglestats();
		else
			renderer->toggleFrameNum();

		renderer->forceUpdate();
		break;
	case 'h':
		state->hullsOn = !state->hullsOn;
		viewer.msgQueueToMex.addMessage("togglePolygons", double(state->hullsOn));

		for ( auto& it : renderer->allSceneObjects(GraphicObjectTypes::Polygons) )
			it.second->setRenderable(state->hullsOn);

		renderer->forceUpdate();
		break;
	case 'l':
		renderer->toggleLabels();
		viewer.msgQueueToMex.addMessage("toggleLabels", 0.0);
		renderer->forceUpdate();
		break;
	case 'p':
		if ( state->ctrlDown )
		{
			renderer->captureWindow(NULL);
			renderer->forceUpdate();
		}
		break;
	case 'r':
		renderer->resetRootWorldTransform();
		renderer->forceUpdate();
		break;
	case 's':
		viewer.rotate = !viewer.rotate;
		viewer.msgQueueToMex.addMessage("rotate", (double)viewer.rotate);
		break;
	case 'w':
		state->widgetOn = !state->widgetOn;
		setObjectTypeVisibility(viewer, GraphicObjectTypes::Widget, state->widgetOn);
		renderer->forceUpdate();
		break;
	case 'x':
		viewer.msgQueueToMex.addMessage("centerSelectedPolygon", 1.0);
		renderer->forceUpdate();
		break;
	default:
		if ( key >= '0' && key <= '9' )
			viewer.msgQueueToMex.addMessage("keyDown", "number", double(key - '0'));
		break;
	}

	// Not passed on to super: an unhandled key would only make the system beep
}

@end

//////////////////////////////////////////////////////////////////////////
// Window delegate
//////////////////////////////////////////////////////////////////////////

@interface D3dWindowDelegate : NSObject <NSWindowDelegate, NSApplicationDelegate>
// Non-owning; cleared before the state it points at goes away
@property (nonatomic, assign) MacWindowState* state;
@end

@implementation D3dWindowDelegate

- (void)windowWillClose:(NSNotification*)notification
{
	if ( self.state != nullptr )
		self.state->running = false;

	// The run loop may be waiting for an event
	postWakeEvent();
}

// Quit (Cmd+Q, the Dock) ends the run loop instead of the process, so that
// runMacWindow returns and the viewer is torn down in order
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)sender
{
	if ( self.state == nullptr )
		return NSTerminateNow;

	self.state->running = false;
	postWakeEvent();

	return NSTerminateCancel;
}

- (void)windowDidMiniaturize:(NSNotification*)notification
{
	Renderer* renderer = rendererOf(self.state);
	if ( renderer != nullptr )
		renderer->setRendering(false);
}

- (void)windowDidDeminiaturize:(NSNotification*)notification
{
	Renderer* renderer = rendererOf(self.state);
	if ( renderer == nullptr )
		return;

	renderer->setRendering(true);
	renderer->forceUpdate();
}

@end

//////////////////////////////////////////////////////////////////////////
// Application setup and the run loop
//////////////////////////////////////////////////////////////////////////

namespace
{
	// A minimal main menu, so that Cmd+Q, Cmd+W and Cmd+M work as expected
	void installMainMenu(NSString* appName)
	{
		NSMenu* mainMenu = [[NSMenu alloc] init];

		NSMenuItem* appItem = [[NSMenuItem alloc] init];
		[mainMenu addItem:appItem];

		NSMenu* appMenu = [[NSMenu alloc] init];
		[appMenu addItemWithTitle:[@"Hide " stringByAppendingString:appName] action:@selector(hide:) keyEquivalent:@"h"];
		[appMenu addItem:[NSMenuItem separatorItem]];
		[appMenu addItemWithTitle:[@"Quit " stringByAppendingString:appName] action:@selector(terminate:) keyEquivalent:@"q"];
		appItem.submenu = appMenu;

		NSMenuItem* windowItem = [[NSMenuItem alloc] init];
		[mainMenu addItem:windowItem];

		NSMenu* windowMenu = [[NSMenu alloc] initWithTitle:@"Window"];
		[windowMenu addItemWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
		[windowMenu addItemWithTitle:@"Close" action:@selector(performClose:) keyEquivalent:@"w"];
		windowItem.submenu = windowMenu;

		NSApp.mainMenu = mainMenu;
		NSApp.windowsMenu = windowMenu;
	}

	// Removes the queue's wake callback on every way out of the run loop
	class WakeCallbackGuard
	{
	public:
		explicit WakeCallbackGuard(MessageQueue& queueIn)
			: queue(queueIn)
		{
			// The callback captures nothing, so an invocation that is still in
			// flight on another thread after it is removed is harmless
			queue.setWakeCallback([]() { postWakeEvent(); });
		}

		~WakeCallbackGuard()
		{
			queue.setWakeCallback(nullptr);
		}

		WakeCallbackGuard(const WakeCallbackGuard&) = delete;
		WakeCallbackGuard& operator=(const WakeCallbackGuard&) = delete;

	private:
		MessageQueue& queue;
	};

	// Dispatches the events that are waiting. With a wait date the call sleeps
	// until the first event arrives (or the date passes) before it does so.
	void pumpEvents(NSDate* waitUntil)
	{
		NSDate* until = waitUntil;
		for ( ;; )
		{
			NSEvent* event = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:until inMode:NSDefaultRunLoopMode dequeue:YES];
			if ( event == nil )
				break;

			[NSApp sendEvent:event];

			// Only the first event is worth waiting for
			until = [NSDate distantPast];
		}

		[NSApp updateWindows];
	}

	// The body of the viewer: process commands, animate, render, sleep
	void runLoop(MacWindowState& state)
	{
		ViewerContext& viewer = *state.viewer;
		Renderer* renderer = viewer.renderer.get();

		// Registered before open() so that no wake-up can be missed
		WakeCallbackGuard wakeGuard(viewer.msgQueueToDirectX);

		viewer.msgQueueToDirectX.open();
		viewer.rendererInit = true;

		while ( state.running )
		{
			@autoreleasepool
			{
				// How long may the loop sleep waiting for input? Not at all while
				// there is work, briefly while animating, and otherwise until
				// something happens (or the shader files are due for a check).
				const bool busy = viewer.capture || renderer->needsUpdate() || viewer.msgQueueToDirectX.getNumMessages() > 0;

				NSDate* waitUntil = [NSDate distantPast];
				if ( !busy )
				{
					if ( viewer.play || viewer.rotate )
						waitUntil = [NSDate dateWithTimeIntervalSinceNow:0.001];
					else if ( viewer.updateShaders )
						waitUntil = [NSDate dateWithTimeIntervalSinceNow:0.25];
					else
						waitUntil = [NSDate distantFuture];
				}

				pumpEvents(waitUntil);
				if ( !state.running )
					break;

				// Commands from the client; a close message ends the loop
				if ( viewer.msgQueueToDirectX.getNumMessages() > 0 && !viewer.msgQueueToDirectX.processNext(viewer) )
					break;

				// Update any time-related parts of renderer
				updateTime(state);
				updateCapture(state);

				// This function checks if renderer needs update then calls renderAll()
				renderer->renderUpdate();
			}
		}
	}
}

int runMacWindow(ViewerContext& viewer, const std::string& rootDir, unsigned int width, unsigned int height)
{
	@autoreleasepool
	{
		MacWindowState state;
		state.viewer = &viewer;

		// Application ////////////////////////////////////////////////////////

		[NSApplication sharedApplication];
		[NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
		installMainMenu(@"LEVer 3D viewer");

		// Window and Metal view //////////////////////////////////////////////

		const NSRect contentRect = NSMakeRect(0.0, 0.0, MAX(width, 1u), MAX(height, 1u));
		const NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;

		NSWindow* window = [[NSWindow alloc] initWithContentRect:contentRect styleMask:style backing:NSBackingStoreBuffered defer:NO];
		if ( window == nil )
		{
			reportError(viewer, "Unable to create window!");
			return 1;
		}

		// The window is released by ARC, not by AppKit when it closes
		window.releasedWhenClosed = NO;
		window.title = @"LEVer 3D viewer";

		D3dMetalView* view = [[D3dMetalView alloc] initWithFrame:contentRect];
		D3dWindowDelegate* delegate = [[D3dWindowDelegate alloc] init];
		delegate.state = &state;

		window.contentView = view;
		window.delegate = delegate;
		NSApp.delegate = delegate;
		[window center];
		[window makeFirstResponder:view];

		view.layer.contentsScale = window.backingScaleFactor;

		// Renderer ///////////////////////////////////////////////////////////

		bool initialized = false;
		try
		{
			// The viewport is in pixels, which on a Retina display is more than points
			const NSSize pixelSize = [view pixelSize];
			const Vec<int> viewportSize((int)pixelSize.width, (int)pixelSize.height, 1);

			if ( viewer.initRenderResources(rootDir, viewportSize, (__bridge void*)view.layer) == 0 )
			{
				attachWidget(viewer, arrowFaces, numArrowFaces/3, arrowVerts, numArrowVerts/3, arrowNorms, numArrowNorms/3,
					sphereFaces, numSphereFaces/3, sphereVerts, numSphereVerts/3, sphereNorms, numSphereNorms/3);

				initialized = true;
			}
			else
			{
				reportError(viewer, "Unable to initialize the renderer!");
			}
		}
		catch ( const std::exception& e )
		{
			reportError(viewer, e.what());
		}
		catch ( const std::string& e )
		{
			reportError(viewer, e);
		}
		catch ( ... )
		{
			reportError(viewer, "Caught an unknown error!");
		}

		if ( initialized )
		{
			// Let D3dLib request a window resize without knowing about NSWindow.
			// Sizes are in pixels; the callback is cleared before the window goes away.
			viewer.onSetWindowSize = [window](int w, int h)
			{
				const CGFloat scale = window.backingScaleFactor;
				[window setContentSize:NSMakeSize(w / scale, h / scale)];
			};

			// From here on the view and the delegate act on the viewer
			view.state = &state;

			[NSApp finishLaunching];
			[window makeKeyAndOrderFront:nil];

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
			// A bare executable (no app bundle) does not come to the front by itself
			[NSApp activateIgnoringOtherApps:YES];
#pragma clang diagnostic pop

			try
			{
				runLoop(state);
			}
			catch ( const std::exception& e )
			{
				reportError(viewer, e.what());
			}
			catch ( const std::string& e )
			{
				reportError(viewer, e);
			}
			catch ( ... )
			{
				reportError(viewer, "Caught an unknown error!");
			}

			viewer.rendererInit = false;
			viewer.msgQueueToDirectX.close();

			if ( viewer.renderer )
			{
				viewer.renderer->setRendering(false);

				for ( int i = 0; i < GraphicObjectTypes::NumGO; ++i )
					viewer.renderer->removeSceneObjects((GraphicObjectTypes)i);
			}
		}

		// Teardown: nothing may reach the viewer through the window anymore
		view.state = nullptr;
		delegate.state = nullptr;
		viewer.onSetWindowSize = nullptr;

		// Release the swap chain before the layer it presents to goes away
		viewer.shutdownRenderResources();

		window.delegate = nil;
		NSApp.delegate = nil;
		[window close];

		viewer.msgQueueToMex.addMessage("loadDone", 0);
		viewer.msgQueueToMex.addMessage("close", 1.0);

		return initialized ? 0 : 1;
	}
}

#endif // __APPLE__
