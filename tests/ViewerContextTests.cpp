////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#include "TestFramework.h"

#include "Global/ErrorMsg.h"
#include "Global/ViewerContext.h"

#include "D3d/Camera.h"
#include "D3d/Renderer.h"
#include "D3d/SceneNode.h"

#include "Messages/AnimMessages.h"
#include "Messages/LoadMessages.h"
#include "Messages/RenderMessages.h"
#include "Messages/ViewMessages.h"

#include <atomic>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

// A ViewerContext is the whole of one viewer's state. These tests stand two of
// them up side by side in the same process and check that nothing leaks from
// one to the other, which can only hold if D3dLib keeps no global state.
//
// Everything here is headless: no window, no D3D device, no renderer.

// The context owns its queues, so it must stay put
static_assert(!std::is_copy_constructible<ViewerContext>::value, "ViewerContext must not be copyable");
static_assert(!std::is_copy_assignable<ViewerContext>::value, "ViewerContext must not be copy-assignable");
static_assert(!std::is_move_constructible<ViewerContext>::value, "ViewerContext must not be movable");
static_assert(!std::is_move_assignable<ViewerContext>::value, "ViewerContext must not be move-assignable");

namespace
{
	// Platform error codes as D3dLib sees them: plain longs (these are the
	// Windows E_OUTOFMEMORY and E_FAIL HRESULT values), so no OS header is needed.
	const long hrOutOfMemory = static_cast<long>(0x8007000EUL);
	const long hrFail = static_cast<long>(0x80004005UL);

	// Records which context it was processed against and replies on that context
	class TagMessage : public Message
	{
	public:
		TagMessage(double tag, std::vector<ViewerContext*>* seen = nullptr) : tag(tag), seen(seen) {}

	protected:
		bool process(ViewerContext& ctx) override
		{
			if ( seen )
				seen->push_back(&ctx);

			ctx.msgQueueToMex.addMessage("tag", tag);
			return true;
		}

	private:
		double tag;
		std::vector<ViewerContext*>* seen;
	};

	bool contains(const std::string& text, const std::string& part)
	{
		return text.find(part) != std::string::npos;
	}

	// Runs every queued command of ctx; returns how many reported success
	int drain(ViewerContext& ctx)
	{
		int succeeded = 0;
		while ( ctx.msgQueueToDirectX.getNumMessages() > 0 )
		{
			if ( ctx.msgQueueToDirectX.processNext(ctx) )
				++succeeded;
		}

		return succeeded;
	}
}

TEST_CASE(ViewerContext, DefaultStateIsEmptyAndIdle)
{
	ViewerContext ctx;

	CHECK(ctx.renderer == nullptr);
	CHECK(ctx.cameraDefaultMesh == nullptr);
	CHECK(ctx.cameraWidget == nullptr);
	CHECK(ctx.cameraText == nullptr);

	CHECK_EQ(ctx.msgQueueToDirectX.getNumMessages(), size_t(0));
	CHECK(ctx.msgQueueToMex.isempty());
	CHECK(!ctx.msgQueueToMex.hasError());

	CHECK(!ctx.rendererInit.load());
	CHECK(ctx.updateShaders);
	CHECK(!ctx.play);
	CHECK(!ctx.rotate);
	CHECK(!ctx.capture);
	CHECK_NEAR(ctx.framesPerSec, 5.0, 1e-6);

	CHECK(ctx.polygonRootNodes.empty());
	CHECK(!ctx.onSetWindowSize);
}

TEST_CASE(ViewerContext, TwoContextsHaveDistinctQueues)
{
	ViewerContext a;
	ViewerContext b;

	CHECK(&a.msgQueueToDirectX != &b.msgQueueToDirectX);
	CHECK(&a.msgQueueToMex != &b.msgQueueToMex);

	// Each queue notifies only its own wake callback
	std::atomic<int> wakesA{0};
	std::atomic<int> wakesB{0};
	a.msgQueueToDirectX.setWakeCallback([&wakesA]() { ++wakesA; });
	b.msgQueueToDirectX.setWakeCallback([&wakesB]() { ++wakesB; });

	a.msgQueueToDirectX.open();
	CHECK_EQ(wakesA.load(), 1);
	CHECK_EQ(wakesB.load(), 0);

	b.msgQueueToDirectX.open();
	b.msgQueueToDirectX.close();
	CHECK_EQ(wakesA.load(), 1);
	CHECK_EQ(wakesB.load(), 2);

	a.msgQueueToDirectX.setWakeCallback(nullptr);
	b.msgQueueToDirectX.setWakeCallback(nullptr);
}

TEST_CASE(ViewerContext, MessageQueuesAreIsolated)
{
	ViewerContext a;
	ViewerContext b;
	a.msgQueueToDirectX.open();
	b.msgQueueToDirectX.open();

	std::vector<ViewerContext*> seen;

	CHECK(a.msgQueueToDirectX.pushMessage(new TagMessage(1.0, &seen)));
	CHECK(a.msgQueueToDirectX.pushMessage(new TagMessage(2.0, &seen)));
	CHECK(b.msgQueueToDirectX.pushMessage(new TagMessage(10.0, &seen)));

	CHECK_EQ(a.msgQueueToDirectX.getNumMessages(), size_t(2));
	CHECK_EQ(b.msgQueueToDirectX.getNumMessages(), size_t(1));

	// Draining A leaves B's pending command alone
	CHECK_EQ(drain(a), 2);
	CHECK_EQ(a.msgQueueToDirectX.getNumMessages(), size_t(0));
	CHECK_EQ(b.msgQueueToDirectX.getNumMessages(), size_t(1));

	CHECK_EQ(drain(b), 1);

	// Each message was handed the context whose queue it came from
	REQUIRE(seen.size() == 3);
	CHECK(seen[0] == &a);
	CHECK(seen[1] == &a);
	CHECK(seen[2] == &b);

	// ...and its reply landed on that context only
	std::vector<RtnMessage> repliesA = a.msgQueueToMex.flushQueue();
	std::vector<RtnMessage> repliesB = b.msgQueueToMex.flushQueue();

	REQUIRE(repliesA.size() == 2);
	CHECK_EQ(repliesA[0].command, std::string("tag"));
	CHECK_NEAR(repliesA[0].val1, 1.0, 1e-12);
	CHECK_NEAR(repliesA[1].val1, 2.0, 1e-12);

	REQUIRE(repliesB.size() == 1);
	CHECK_NEAR(repliesB[0].val1, 10.0, 1e-12);
}

TEST_CASE(ViewerContext, ClosingOneQueueLeavesTheOtherOpen)
{
	ViewerContext a;
	ViewerContext b;
	a.msgQueueToDirectX.open();
	b.msgQueueToDirectX.open();

	CHECK(a.msgQueueToDirectX.pushMessage(new TagMessage(1.0)));
	CHECK(b.msgQueueToDirectX.pushMessage(new TagMessage(2.0)));

	// close() discards A's pending work
	a.msgQueueToDirectX.close();

	CHECK_EQ(a.msgQueueToDirectX.getNumMessages(), size_t(0));
	CHECK_EQ(b.msgQueueToDirectX.getNumMessages(), size_t(1));

	// B still accepts and runs commands
	CHECK(b.msgQueueToDirectX.pushMessage(new TagMessage(3.0)));
	CHECK_EQ(drain(b), 2);
	CHECK(a.msgQueueToMex.isempty());
	CHECK_EQ(b.msgQueueToMex.size(), size_t(2));
}

TEST_CASE(ViewerContext, ReturnQueuesAreIsolated)
{
	ViewerContext a;
	ViewerContext b;

	a.msgQueueToMex.addMessage("timeChange", 3.0);
	a.msgQueueToMex.addMessage("loadDone", 0.0);

	CHECK_EQ(a.msgQueueToMex.size(), size_t(1));
	CHECK(a.msgQueueToMex.doneLoading());

	CHECK(b.msgQueueToMex.isempty());
	CHECK(!b.msgQueueToMex.doneLoading());

	b.msgQueueToMex.addMessage("play", 1.0);
	a.msgQueueToMex.clear();

	CHECK(a.msgQueueToMex.isempty());
	CHECK(!a.msgQueueToMex.doneLoading());
	CHECK_EQ(b.msgQueueToMex.size(), size_t(1));
	CHECK_EQ(b.msgQueueToMex.getNextMessage().command, std::string("play"));
}

TEST_CASE(ViewerContext, ErrorMessagesAreIsolatedAndTagged)
{
	ViewerContext a;
	ViewerContext b;

	a.addErrorMessage("Something broke!", "SomeFile.cpp", 42);

	CHECK(a.msgQueueToMex.hasError());
	CHECK(!b.msgQueueToMex.hasError());
	CHECK(b.msgQueueToMex.isempty());

	RtnMessage err = a.msgQueueToMex.getNextMessage();
	CHECK_EQ(err.command, std::string("error"));
	CHECK_EQ(err.message, std::string("Something broke! In file:SomeFile.cpp line 42"));
}

// Regression: the line number used to be sprintf'd into a char[5], which
// overflowed for any line >= 10000.
TEST_CASE(ViewerContext, ErrorMessageHandlesLargeLineNumbers)
{
	ViewerContext ctx;

	ctx.addErrorMessage("Big file", "Generated.cpp", 1234567);
	ctx.addErrorMessage("Odd line", "Generated.cpp", -1);
	ctx.addErrorMessage("No file", nullptr, 7);

	std::vector<RtnMessage> errors = ctx.msgQueueToMex.flushQueue();
	REQUIRE(errors.size() == 3);
	CHECK_EQ(errors[0].message, std::string("Big file In file:Generated.cpp line 1234567"));
	CHECK_EQ(errors[1].message, std::string("Odd line In file:Generated.cpp line -1"));
	CHECK(contains(errors[2].message, "line 7"));
}

TEST_CASE(ViewerContext, HrErrorMessagesAreIsolatedAndTagged)
{
	ViewerContext a;
	ViewerContext b;

	b.addHrErrorMessage(hrOutOfMemory, "Device.cpp", 123456);

	CHECK(b.msgQueueToMex.hasError());
	CHECK(!a.msgQueueToMex.hasError());
	CHECK(a.msgQueueToMex.isempty());

	RtnMessage err = b.msgQueueToMex.getNextMessage();
	CHECK_EQ(err.command, std::string("error"));
	CHECK(contains(err.message, " With val: " + std::to_string(hrOutOfMemory)));
	CHECK(contains(err.message, " In file:Device.cpp line 123456"));
}

TEST_CASE(ViewerContext, ErrorMacrosTargetTheGivenContext)
{
	ViewerContext a;
	ViewerContext b;
	ViewerContext* none = nullptr;

	sendErrMessage(a, "by reference");
	sendErrMessage(&b, "by pointer");
	sendHrErrMessage(b, hrFail);

	// A null context drops the message instead of crashing
	sendErrMessage(none, "dropped");
	sendHrErrMessage(none, hrFail);

	std::vector<RtnMessage> errorsA = a.msgQueueToMex.flushQueue();
	std::vector<RtnMessage> errorsB = b.msgQueueToMex.flushQueue();

	REQUIRE(errorsA.size() == 1);
	CHECK(contains(errorsA[0].message, "by reference In file:"));
	CHECK(contains(errorsA[0].message, "ViewerContextTests.cpp"));

	REQUIRE(errorsB.size() == 2);
	CHECK(contains(errorsB[0].message, "by pointer In file:"));
	CHECK(contains(errorsB[1].message, " With val: " + std::to_string(hrFail)));
}

// The scene root reports misuse to the viewer it was created for
TEST_CASE(ViewerContext, SceneRootReportsErrorsToItsOwnContext)
{
	ViewerContext a;
	ViewerContext b;

	RootSceneNode rootA(&a);
	RootSceneNode rootB(&b);
	RootSceneNode rootNone;

	SceneNode child(GraphicObjectTypes::Group);

	// Attaching straight to a root is rejected
	child.attachToParentNode(&rootA);
	CHECK(a.msgQueueToMex.hasError());
	CHECK(!b.msgQueueToMex.hasError());

	a.msgQueueToMex.clear();
	child.attachToParentNode(&rootB);
	child.attachToParentNode(&rootNone);
	CHECK(!a.msgQueueToMex.hasError());
	CHECK_EQ(b.msgQueueToMex.size(), size_t(1));
}

TEST_CASE(ViewerContext, PolygonRootNodesAreIsolated)
{
	ViewerContext a;
	ViewerContext b;

	SceneNode frame0(GraphicObjectTypes::Group);
	SceneNode frame1(GraphicObjectTypes::Group);

	a.polygonRootNodes.push_back(&frame0);
	a.polygonRootNodes.push_back(&frame1);

	CHECK_EQ(a.polygonRootNodes.size(), size_t(2));
	CHECK(b.polygonRootNodes.empty());

	b.polygonRootNodes.push_back(nullptr);
	a.polygonRootNodes.clear();

	CHECK(a.polygonRootNodes.empty());
	CHECK_EQ(b.polygonRootNodes.size(), size_t(1));
}

TEST_CASE(ViewerContext, ShutdownClearsOnlyItsOwnPolygonRoots)
{
	ViewerContext a;
	ViewerContext b;

	SceneNode frameA(GraphicObjectTypes::Group);
	SceneNode frameB(GraphicObjectTypes::Group);

	a.polygonRootNodes.push_back(&frameA);
	b.polygonRootNodes.push_back(&frameB);
	a.rendererInit = true;
	b.rendererInit = true;

	// Safe with no renderer, and safe to repeat
	a.shutdownRenderResources();
	a.shutdownRenderResources();

	CHECK(a.polygonRootNodes.empty());
	CHECK(!a.rendererInit.load());
	CHECK(a.renderer == nullptr);

	REQUIRE(b.polygonRootNodes.size() == 1);
	CHECK(b.polygonRootNodes[0] == &frameB);
	CHECK(b.rendererInit.load());
}

// Regression: stale per-frame polygon parents must not survive a "delete all"
TEST_CASE(ViewerContext, DeleteAllPolysWithoutRendererIsHarmless)
{
	ViewerContext a;
	ViewerContext b;
	a.msgQueueToDirectX.open();

	SceneNode frameB(GraphicObjectTypes::Group);
	b.polygonRootNodes.push_back(&frameB);

	CHECK(a.msgQueueToDirectX.pushMessage(new MessageDeleteAllPolys()));
	CHECK(a.msgQueueToDirectX.pushMessage(new MessageDeletePoly(3)));
	CHECK_EQ(drain(a), 2);

	CHECK_EQ(b.polygonRootNodes.size(), size_t(1));
	CHECK(!a.msgQueueToMex.hasError());
}

TEST_CASE(ViewerContext, SetWindowSizeCallbacksAreIsolated)
{
	ViewerContext a;
	ViewerContext b;
	ViewerContext headless;
	a.msgQueueToDirectX.open();
	b.msgQueueToDirectX.open();
	headless.msgQueueToDirectX.open();

	std::vector<std::pair<int,int>> sizesA;
	std::vector<std::pair<int,int>> sizesB;

	a.onSetWindowSize = [&sizesA](int w, int h) { sizesA.emplace_back(w, h); };
	b.onSetWindowSize = [&sizesB](int w, int h) { sizesB.emplace_back(w, h); };

	CHECK(a.msgQueueToDirectX.pushMessage(new MessageSetWindowSize(1920, 1080)));
	CHECK(b.msgQueueToDirectX.pushMessage(new MessageSetWindowSize(640, 480)));
	CHECK(b.msgQueueToDirectX.pushMessage(new MessageSetWindowSize(800, 600)));
	CHECK(headless.msgQueueToDirectX.pushMessage(new MessageSetWindowSize(1, 1)));

	CHECK_EQ(drain(a), 1);

	// Only A's window has been asked to resize so far
	REQUIRE(sizesA.size() == 1);
	CHECK_EQ(sizesA[0].first, 1920);
	CHECK_EQ(sizesA[0].second, 1080);
	CHECK(sizesB.empty());

	CHECK_EQ(drain(b), 2);

	REQUIRE(sizesB.size() == 2);
	CHECK_EQ(sizesB[0].first, 640);
	CHECK_EQ(sizesB[0].second, 480);
	CHECK_EQ(sizesB[1].first, 800);
	CHECK_EQ(sizesB[1].second, 600);
	CHECK_EQ(sizesA.size(), size_t(1));

	// With no window attached the request succeeds as a no-op
	CHECK_EQ(drain(headless), 1);

	// Detaching the window (as teardown does) stops further callbacks
	a.onSetWindowSize = nullptr;
	CHECK(a.msgQueueToDirectX.pushMessage(new MessageSetWindowSize(10, 10)));
	CHECK_EQ(drain(a), 1);
	CHECK_EQ(sizesA.size(), size_t(1));
}

TEST_CASE(ViewerContext, AnimationFlagsAreIsolated)
{
	ViewerContext a;
	ViewerContext b;
	a.msgQueueToDirectX.open();
	b.msgQueueToDirectX.open();

	CHECK(a.msgQueueToDirectX.pushMessage(new MessageSetPlayMovie(true)));
	CHECK(b.msgQueueToDirectX.pushMessage(new MessageSetSpinning(true)));
	CHECK_EQ(drain(a), 1);
	CHECK_EQ(drain(b), 1);

	CHECK(a.play);
	CHECK(!a.rotate);
	CHECK(!b.play);
	CHECK(b.rotate);

	a.framesPerSec = 30.0f;
	a.updateShaders = false;
	a.capture = true;

	CHECK_NEAR(b.framesPerSec, 5.0, 1e-6);
	CHECK(b.updateShaders);
	CHECK(!b.capture);

	CHECK(a.msgQueueToDirectX.pushMessage(new MessageSetPlayMovie(false)));
	CHECK_EQ(drain(a), 1);
	CHECK(!a.play);
	CHECK(b.rotate);
}

// Commands that need a renderer fail cleanly (rather than crash) on a context
// that has none, and the failure stays on that context's queue.
TEST_CASE(ViewerContext, RendererCommandsFailCleanlyWithoutRenderer)
{
	ViewerContext a;
	ViewerContext b;
	a.msgQueueToDirectX.open();
	b.msgQueueToDirectX.open();

	a.msgQueueToDirectX.pushMessage(new MessageUpdateRender());
	a.msgQueueToDirectX.pushMessage(new MessageResetView());
	a.msgQueueToDirectX.pushMessage(new MessageSetMovieFrame(2));
	a.msgQueueToDirectX.pushMessage(new MessageTakeControl());
	a.msgQueueToDirectX.pushMessage(new MessageReleaseControl());
	a.msgQueueToDirectX.pushMessage(new MessageCaptureSpinMovie());
	a.msgQueueToDirectX.pushMessage(new MessageShowObjectType(GraphicObjectTypes::Widget, false));
	a.msgQueueToDirectX.pushMessage(new MessageInitVolume(1, 1, Vec<size_t>(2, 2, 2), Vec<float>(1.0f, 1.0f, 1.0f), false));

	CHECK(b.msgQueueToDirectX.pushMessage(new TagMessage(5.0)));

	CHECK_EQ(drain(a), 0);
	CHECK(!a.capture);
	CHECK(!a.rotate);

	// The close command always asks the loop to stop
	a.msgQueueToDirectX.pushMessage(new MessageClose());
	CHECK(!a.msgQueueToDirectX.processNext(a));

	// B is unaffected by A's failures
	CHECK_EQ(drain(b), 1);
	CHECK_EQ(b.msgQueueToMex.size(), size_t(1));
}

// Two viewers, each pumped by its own "render thread", fed concurrently
TEST_CASE(ViewerContext, ContextsRunConcurrentlyWithoutCrosstalk)
{
	const int messagesPerContext = 500;

	ViewerContext a;
	ViewerContext b;
	a.msgQueueToDirectX.open();
	b.msgQueueToDirectX.open();

	std::atomic<bool> stop{false};
	auto pump = [&stop](ViewerContext& ctx)
	{
		while ( !stop || ctx.msgQueueToDirectX.getNumMessages() > 0 )
		{
			if ( ctx.msgQueueToDirectX.getNumMessages() > 0 )
				ctx.msgQueueToDirectX.processNext(ctx);
			else
				std::this_thread::yield();
		}
	};

	std::thread renderA(pump, std::ref(a));
	std::thread renderB(pump, std::ref(b));

	auto feed = [messagesPerContext](ViewerContext& ctx, double base)
	{
		for ( int i = 0; i < messagesPerContext; ++i )
			ctx.msgQueueToDirectX.pushMessage(new TagMessage(base + i));
	};

	std::thread clientA(feed, std::ref(a), 0.0);
	std::thread clientB(feed, std::ref(b), 1000000.0);

	clientA.join();
	clientB.join();
	stop = true;
	renderA.join();
	renderB.join();

	std::vector<RtnMessage> repliesA = a.msgQueueToMex.flushQueue();
	std::vector<RtnMessage> repliesB = b.msgQueueToMex.flushQueue();

	REQUIRE(repliesA.size() == size_t(messagesPerContext));
	REQUIRE(repliesB.size() == size_t(messagesPerContext));

	// In order, and every reply belongs to the context it was read from
	bool orderedA = true;
	bool orderedB = true;
	for ( int i = 0; i < messagesPerContext; ++i )
	{
		orderedA = orderedA && (repliesA[i].val1 == double(i));
		orderedB = orderedB && (repliesB[i].val1 == 1000000.0 + i);
	}
	CHECK(orderedA);
	CHECK(orderedB);
}

// A renderer created without a context has no cameras to offer and must not
// reach for anyone else's.
TEST_CASE(ViewerContext, RendererWithoutContextHasNoCameras)
{
	ViewerContext ctx;
	const Vec<int> viewport(640, 480, 1);
	ctx.cameraText = std::make_unique<TextCamera>(Vec<float>(0.0f, 0.0f, -3.0f), Vec<float>(0.0f, 0.0f, 0.0f), Vec<float>(0.0f, 1.0f, 0.0f), viewport);

	// Constructing a Renderer does not create a device (init() does)
	Renderer detached;
	Renderer attached(&ctx);

	CHECK(detached.getContext() == nullptr);
	CHECK(detached.getTextCamera() == nullptr);
	CHECK(detached.getMeshCamera() == nullptr);
	CHECK(detached.getWidgetCamera() == nullptr);

	CHECK(attached.getContext() == &ctx);
	CHECK(attached.getTextCamera() == ctx.cameraText.get());
	CHECK(attached.getMeshCamera() == nullptr);
}
