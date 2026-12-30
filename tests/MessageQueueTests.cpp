////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#include "TestFramework.h"

#include "Global/ViewerContext.h"
#include "Messages/MessageQueue.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

// Every test uses its own local MessageQueue and ViewerContext: there is no
// shared state between tests (or anywhere else in D3dLib).

namespace
{
	using namespace std::chrono_literals;

	// How long a producer is given to (incorrectly) return before we conclude it is blocked
	const auto blockedObservation = 50ms;
	// Upper bound on how long a woken producer may take to return
	const auto promptWake = 2s;

	// Shared, thread-safe observations about a message's lifetime
	struct Probe
	{
		std::atomic<int> processed{0};
		std::atomic<int> destroyed{0};
	};

	class TestMessage : public Message
	{
	public:
		TestMessage(Probe& probe, int id = 0, std::vector<int>* order = nullptr, bool result = true)
			: probe(probe), id(id), order(order), result(result)
		{}

		~TestMessage() override { ++probe.destroyed; }

	protected:
		bool process(ViewerContext& /*ctx*/) override
		{
			// order is only ever touched by the single consuming thread
			if ( order )
				order->push_back(id);

			++probe.processed;
			return result;
		}

	private:
		Probe& probe;
		int id;
		std::vector<int>* order;
		bool result;
	};

	// Portable stand-in for the consumer's wake-up primitive (the window layer
	// uses a Win32 auto-reset event): set() latches, a successful wait consumes.
	class WakeSignal
	{
	public:
		void set()
		{
			{
				std::lock_guard<std::mutex> lock(mutex);
				signaled = true;
			}
			cv.notify_all();
		}

		template <typename Rep, typename Period>
		bool waitFor(std::chrono::duration<Rep, Period> timeout)
		{
			std::unique_lock<std::mutex> lock(mutex);
			if ( !cv.wait_for(lock, timeout, [this]() { return signaled; }) )
				return false;

			signaled = false;
			return true;
		}

	private:
		std::mutex mutex;
		std::condition_variable cv;
		bool signaled{false};
	};

	// A producer thread performing one blocking pushMessage(..., true).
	// On scope exit the queue is closed first, so a failed REQUIRE can never
	// leave the thread blocked (and the test hung) on join.
	class BlockingProducer
	{
	public:
		BlockingProducer(MessageQueue& queue, Probe& probe, Message* message)
			: queue(queue), finished(done.get_future())
		{
			thread = std::thread([this, &queue, &probe, message]()
			{
				pushResult = queue.pushMessage(message, true);
				processedAtReturn = probe.processed.load();
				returned = true;
				done.set_value();
			});
		}

		~BlockingProducer()
		{
			queue.close();
			thread.join();
		}

		bool hasReturned() const { return returned; }
		bool waitForReturn() { return finished.wait_for(promptWake) == std::future_status::ready; }

		bool getPushResult() const { return pushResult; }
		int getProcessedAtReturn() const { return processedAtReturn; }

	private:
		MessageQueue& queue;
		std::promise<void> done;
		std::future<void> finished;
		std::thread thread;

		std::atomic<bool> returned{false};
		std::atomic<bool> pushResult{false};
		std::atomic<int> processedAtReturn{-1};
	};
}

TEST_CASE(MessageQueue, ProcessesMessagesInFifoOrder)
{
	ViewerContext ctx;
	Probe probe;
	std::vector<int> order;

	MessageQueue queue(true);
	queue.open();

	for ( int id = 1; id <= 5; ++id )
		CHECK(queue.pushMessage(new TestMessage(probe, id, &order)));

	CHECK_EQ(queue.getNumMessages(), size_t(5));

	for ( int i = 0; i < 5; ++i )
		CHECK(queue.processNext(ctx));

	CHECK(order == std::vector<int>({1, 2, 3, 4, 5}));
	CHECK_EQ(queue.getNumMessages(), size_t(0));

	// Each message is processed exactly once and then freed by the queue
	CHECK_EQ(probe.processed.load(), 5);
	CHECK_EQ(probe.destroyed.load(), 5);
}

// Regression: processNext() used to front()/pop() an empty std::queue (UB).
TEST_CASE(MessageQueue, ProcessNextOnEmptyQueueIsSafe)
{
	ViewerContext ctx;
	MessageQueue queue(true);

	// Never opened
	CHECK(queue.processNext(ctx));
	CHECK_EQ(queue.getNumMessages(), size_t(0));

	queue.open();
	for ( int i = 0; i < 100; ++i )
		CHECK(queue.processNext(ctx));

	// Drained queue behaves the same as a never-filled one
	Probe probe;
	CHECK(queue.pushMessage(new TestMessage(probe)));
	CHECK(queue.processNext(ctx));
	CHECK(queue.processNext(ctx));
	CHECK(queue.processNext(ctx));

	CHECK_EQ(probe.processed.load(), 1);
	CHECK_EQ(probe.destroyed.load(), 1);
	CHECK_EQ(queue.getNumMessages(), size_t(0));

	// The queue is still usable afterwards
	CHECK(queue.pushMessage(new TestMessage(probe)));
	CHECK(queue.processNext(ctx));
	CHECK_EQ(probe.processed.load(), 2);
}

TEST_CASE(MessageQueue, ProcessNextReportsMessageFailure)
{
	ViewerContext ctx;
	Probe probe;
	MessageQueue queue(true);
	queue.open();

	CHECK(queue.pushMessage(new TestMessage(probe, 0, nullptr, false)));
	CHECK(queue.pushMessage(new TestMessage(probe, 1, nullptr, true)));

	CHECK(!queue.processNext(ctx));
	CHECK(queue.processNext(ctx));

	// A failed message is still consumed and freed
	CHECK_EQ(probe.processed.load(), 2);
	CHECK_EQ(probe.destroyed.load(), 2);
}

TEST_CASE(MessageQueue, PushToClosedQueueQueuesWithoutBlocking)
{
	ViewerContext ctx;
	Probe probe;
	{
		MessageQueue queue(true);

		// Not open: reports false and must not wait even when asked to
		CHECK(!queue.pushMessage(new TestMessage(probe), true));
		CHECK(!queue.pushMessage(new TestMessage(probe), false));
		CHECK_EQ(queue.getNumMessages(), size_t(2));

		queue.clear();
		CHECK_EQ(queue.getNumMessages(), size_t(0));
		CHECK_EQ(probe.destroyed.load(), 2);

		// Left pending on purpose: the destructor must free it
		CHECK(!queue.pushMessage(new TestMessage(probe)));
	}

	CHECK_EQ(probe.destroyed.load(), 3);
	CHECK_EQ(probe.processed.load(), 0);
}

TEST_CASE(MessageQueue, ForceWaitIsIgnoredWhenWaitingNotAllowed)
{
	ViewerContext ctx;
	Probe probe;
	MessageQueue queue(false);
	queue.open();

	// Would deadlock this single thread if the queue waited
	CHECK(queue.pushMessage(new TestMessage(probe), true));
	CHECK_EQ(queue.getNumMessages(), size_t(1));

	CHECK(queue.processNext(ctx));
	CHECK_EQ(probe.processed.load(), 1);
}

TEST_CASE(MessageQueue, WorksWithoutWakeCallback)
{
	ViewerContext ctx;
	Probe probe;
	MessageQueue queue(true);

	// The callback is optional: every notifying operation is fine without one
	queue.open();
	CHECK(queue.pushMessage(new TestMessage(probe)));
	CHECK(queue.processNext(ctx));
	queue.close();

	// Removing a callback that was never set is fine too
	queue.setWakeCallback(nullptr);
	queue.setWakeCallback(std::function<void()>());
	queue.open();
	CHECK(queue.pushMessage(new TestMessage(probe)));
	queue.close();

	CHECK_EQ(probe.processed.load(), 1);
	CHECK_EQ(probe.destroyed.load(), 2);
}

TEST_CASE(MessageQueue, WakeCallbackInvokedOnOpenPushAndClose)
{
	ViewerContext ctx;
	Probe probe;
	MessageQueue queue(true);

	std::atomic<int> wakes{0};
	queue.setWakeCallback([&wakes]() { ++wakes; });

	// Registering does not itself wake anything
	CHECK_EQ(wakes.load(), 0);

	// A push to a queue that is not open yet still notifies
	CHECK(!queue.pushMessage(new TestMessage(probe)));
	CHECK_EQ(wakes.load(), 1);

	queue.open();
	CHECK_EQ(wakes.load(), 2);

	CHECK(queue.pushMessage(new TestMessage(probe)));
	CHECK_EQ(wakes.load(), 3);

	// Processing, counting and clearing do not notify; only new work (or open/close) does
	CHECK(queue.processNext(ctx));
	CHECK(queue.processNext(ctx));
	CHECK_EQ(queue.getNumMessages(), size_t(0));
	queue.clear();
	CHECK_EQ(wakes.load(), 3);

	// One notification per push
	CHECK(queue.pushMessage(new TestMessage(probe)));
	CHECK(queue.pushMessage(new TestMessage(probe)));
	CHECK_EQ(wakes.load(), 5);

	queue.close();
	CHECK_EQ(wakes.load(), 6);
	CHECK_EQ(probe.destroyed.load(), 4);
}

TEST_CASE(MessageQueue, WakeCallbackCanBeReplacedAndRemoved)
{
	Probe probe;
	MessageQueue queue(true);
	queue.open();

	std::atomic<int> first{0};
	std::atomic<int> second{0};

	queue.setWakeCallback([&first]() { ++first; });
	CHECK(queue.pushMessage(new TestMessage(probe)));
	CHECK_EQ(first.load(), 1);

	// Replacing: only the newest callback is invoked
	queue.setWakeCallback([&second]() { ++second; });
	CHECK(queue.pushMessage(new TestMessage(probe)));
	CHECK_EQ(first.load(), 1);
	CHECK_EQ(second.load(), 1);

	// Removing: nothing is invoked by push, close or a later open
	queue.setWakeCallback(nullptr);
	CHECK(queue.pushMessage(new TestMessage(probe)));
	queue.close();
	queue.open();
	CHECK_EQ(first.load(), 1);
	CHECK_EQ(second.load(), 1);
}

TEST_CASE(MessageQueue, WakeCallbackReleasedWhenRemovedOrQueueDestroyed)
{
	// The queue must not keep a removed callback (or what it captured) alive
	std::shared_ptr<int> token = std::make_shared<int>(0);
	std::weak_ptr<int> observer = token;

	{
		MessageQueue queue(true);
		queue.setWakeCallback([token]() { ++(*token); });
		token.reset();
		CHECK(!observer.expired());

		queue.open();
		REQUIRE(!observer.expired());
		CHECK_EQ(*observer.lock(), 1);

		queue.setWakeCallback(nullptr);
		CHECK(observer.expired());

		token = std::make_shared<int>(0);
		observer = token;
		queue.setWakeCallback([token]() { ++(*token); });
		token.reset();
		CHECK(!observer.expired());
	}

	CHECK(observer.expired());
}

// The callback runs with the queue lock released, so it may call straight back
// into the queue (any of these would self-deadlock otherwise).
TEST_CASE(MessageQueue, WakeCallbackMayReenterQueue)
{
	ViewerContext ctx;
	Probe probe;
	MessageQueue queue(true);

	std::atomic<int> wakes{0};
	std::atomic<size_t> pendingSeen{0};
	queue.setWakeCallback([&]()
	{
		++wakes;
		pendingSeen = queue.getNumMessages();
		queue.processNext(ctx);
	});

	queue.open();
	CHECK_EQ(wakes.load(), 1);

	// The message is already queued when the callback runs, and the callback drains it
	CHECK(queue.pushMessage(new TestMessage(probe)));
	CHECK_EQ(wakes.load(), 2);
	CHECK_EQ(pendingSeen.load(), size_t(1));
	CHECK_EQ(probe.processed.load(), 1);
	CHECK_EQ(queue.getNumMessages(), size_t(0));

	// A blocking push whose message was consumed inside the callback returns
	// instead of waiting for a consumer that will never come
	auto blockingPush = std::async(std::launch::async, [&]() { return queue.pushMessage(new TestMessage(probe), true); });
	REQUIRE(blockingPush.wait_for(promptWake) == std::future_status::ready);
	CHECK(blockingPush.get());
	CHECK_EQ(probe.processed.load(), 2);

	// A callback may even unregister itself
	std::atomic<int> oneShot{0};
	queue.setWakeCallback([&]()
	{
		++oneShot;
		queue.setWakeCallback(nullptr);
	});
	CHECK(queue.pushMessage(new TestMessage(probe)));
	CHECK(queue.pushMessage(new TestMessage(probe)));
	queue.close();
	CHECK_EQ(oneShot.load(), 1);
}

TEST_CASE(MessageQueue, WakeCallbackWakesWaitingConsumerThread)
{
	ViewerContext ctx;
	Probe probe;
	MessageQueue queue(true);

	WakeSignal signal;
	queue.setWakeCallback([&signal]() { signal.set(); });

	queue.open();
	CHECK(signal.waitFor(0ms));		// consume the open() signal
	CHECK(!signal.waitFor(0ms));

	std::atomic<bool> woken{false};
	std::thread consumer([&]()
	{
		// Mirrors the render loop: sleep on the signal, then drain the queue
		woken = signal.waitFor(10s);
		while ( queue.getNumMessages() > 0 )
			queue.processNext(ctx);
	});

	CHECK(queue.pushMessage(new TestMessage(probe)));
	consumer.join();

	CHECK(woken.load());
	CHECK_EQ(probe.processed.load(), 1);

	queue.setWakeCallback(nullptr);
}

// Registration racing with producers must neither deadlock nor crash, and a
// callback is never invoked concurrently with the queue lock held.
TEST_CASE(MessageQueue, WakeCallbackRegistrationRacesWithProducers)
{
	Probe probe;
	MessageQueue queue(false);
	queue.open();

	const int numProducers = 4;
	const int messagesPerProducer = 500;

	// Shared ownership: an invocation already in flight may outlive its removal
	std::shared_ptr<std::atomic<int>> wakes = std::make_shared<std::atomic<int>>(0);

	std::atomic<bool> stop{false};
	std::thread registrar([&]()
	{
		while ( !stop )
		{
			queue.setWakeCallback([wakes, &queue]() { ++(*wakes); queue.getNumMessages(); });
			queue.setWakeCallback(nullptr);
		}
	});

	std::vector<std::thread> producers;
	for ( int p = 0; p < numProducers; ++p )
	{
		producers.emplace_back([&]()
		{
			for ( int i = 0; i < messagesPerProducer; ++i )
				queue.pushMessage(new TestMessage(probe));
		});
	}

	for ( std::thread& producer : producers )
		producer.join();

	stop = true;
	registrar.join();

	CHECK_EQ(queue.getNumMessages(), size_t(numProducers * messagesPerProducer));
	CHECK(wakes->load() <= numProducers * messagesPerProducer);

	// With the callback installed for good, every push notifies exactly once
	queue.clear();
	wakes->store(0);
	queue.setWakeCallback([wakes]() { ++(*wakes); });

	producers.clear();
	for ( int p = 0; p < numProducers; ++p )
	{
		producers.emplace_back([&]()
		{
			for ( int i = 0; i < messagesPerProducer; ++i )
				queue.pushMessage(new TestMessage(probe));
		});
	}
	for ( std::thread& producer : producers )
		producer.join();

	CHECK_EQ(wakes->load(), numProducers * messagesPerProducer);

	queue.setWakeCallback(nullptr);
	queue.close();
	CHECK_EQ(probe.destroyed.load(), 2 * numProducers * messagesPerProducer);
}

TEST_CASE(MessageQueue, BlockingPushWaitsUntilMessageProcessed)
{
	ViewerContext ctx;
	Probe probe;
	MessageQueue queue(true);
	queue.open();

	BlockingProducer producer(queue, probe, new TestMessage(probe));

	REQUIRE(testfw::waitUntil([&]() { return queue.getNumMessages() == 1; }));

	// Message is queued but unprocessed: the producer must still be blocked
	std::this_thread::sleep_for(blockedObservation);
	CHECK(!producer.hasReturned());
	CHECK_EQ(probe.processed.load(), 0);

	const auto start = std::chrono::steady_clock::now();
	CHECK(queue.processNext(ctx));

	// ...and wake promptly once it has been processed
	REQUIRE(producer.waitForReturn());
	CHECK(std::chrono::steady_clock::now() - start < promptWake);

	CHECK(producer.getPushResult());
	CHECK_EQ(producer.getProcessedAtReturn(), 1);
	CHECK_EQ(probe.destroyed.load(), 1);
}

TEST_CASE(MessageQueue, BlockingPushWaitsForEarlierMessagesToo)
{
	ViewerContext ctx;
	Probe probe;
	std::vector<int> order;

	MessageQueue queue(true);
	queue.open();

	CHECK(queue.pushMessage(new TestMessage(probe, 1, &order)));
	CHECK(queue.pushMessage(new TestMessage(probe, 2, &order)));

	BlockingProducer producer(queue, probe, new TestMessage(probe, 3, &order));
	REQUIRE(testfw::waitUntil([&]() { return queue.getNumMessages() == 3; }));

	// Draining only part of the backlog must not release the producer
	CHECK(queue.processNext(ctx));
	CHECK(queue.processNext(ctx));
	std::this_thread::sleep_for(blockedObservation);
	CHECK(!producer.hasReturned());

	CHECK(queue.processNext(ctx));
	REQUIRE(producer.waitForReturn());

	CHECK_EQ(producer.getProcessedAtReturn(), 3);
	CHECK(order == std::vector<int>({1, 2, 3}));
}

TEST_CASE(MessageQueue, FailedMessageUnblocksWaitingProducer)
{
	ViewerContext ctx;
	Probe probe;
	MessageQueue queue(true);
	queue.open();

	// The failing message is first, so a second message is still pending when
	// the producer is released: only the failure can have woken it.
	CHECK(queue.pushMessage(new TestMessage(probe, 1, nullptr, false)));
	BlockingProducer producer(queue, probe, new TestMessage(probe, 2));
	REQUIRE(testfw::waitUntil([&]() { return queue.getNumMessages() == 2; }));

	std::this_thread::sleep_for(blockedObservation);
	CHECK(!producer.hasReturned());

	CHECK(!queue.processNext(ctx));
	REQUIRE(producer.waitForReturn());

	CHECK_EQ(producer.getProcessedAtReturn(), 1);
	CHECK_EQ(queue.getNumMessages(), size_t(1));
}

TEST_CASE(MessageQueue, CloseUnblocksWaitingProducer)
{
	ViewerContext ctx;
	Probe probe;
	MessageQueue queue(true);
	queue.open();

	BlockingProducer producer(queue, probe, new TestMessage(probe));
	REQUIRE(testfw::waitUntil([&]() { return queue.getNumMessages() == 1; }));

	std::this_thread::sleep_for(blockedObservation);
	CHECK(!producer.hasReturned());

	const auto start = std::chrono::steady_clock::now();
	queue.close();

	REQUIRE(producer.waitForReturn());
	CHECK(std::chrono::steady_clock::now() - start < promptWake);

	// close() discards (and frees) the pending message without processing it
	CHECK_EQ(probe.processed.load(), 0);
	CHECK_EQ(probe.destroyed.load(), 1);
	CHECK_EQ(queue.getNumMessages(), size_t(0));

	// A closed queue rejects further waits until it is reopened
	CHECK(!queue.pushMessage(new TestMessage(probe), true));
	queue.clear();
	CHECK_EQ(probe.destroyed.load(), 2);

	queue.open();
	CHECK(queue.pushMessage(new TestMessage(probe)));
	CHECK(queue.processNext(ctx));
	CHECK_EQ(probe.processed.load(), 1);
}

TEST_CASE(MessageQueue, ManyBlockingProducersAllComplete)
{
	ViewerContext ctx;
	const int numProducers = 4;
	const int messagesPerProducer = 50;

	Probe probe;
	WakeSignal signal;
	MessageQueue queue(true);
	queue.setWakeCallback([&signal]() { signal.set(); });
	queue.open();

	std::atomic<int> producersDone{0};
	std::atomic<int> pushFailures{0};

	std::vector<std::thread> producers;
	for ( int p = 0; p < numProducers; ++p )
	{
		producers.emplace_back([&]()
		{
			for ( int i = 0; i < messagesPerProducer; ++i )
			{
				if ( !queue.pushMessage(new TestMessage(probe), true) )
					++pushFailures;
			}

			++producersDone;
		});
	}

	// Consume on this thread until every producer has been released
	const auto deadline = std::chrono::steady_clock::now() + 30s;
	while ( producersDone < numProducers && std::chrono::steady_clock::now() < deadline )
	{
		signal.waitFor(1ms);
		while ( queue.getNumMessages() > 0 )
			queue.processNext(ctx);
	}

	// Releases any producer still blocked if the loop above timed out
	queue.close();
	for ( std::thread& producer : producers )
		producer.join();

	CHECK_EQ(producersDone.load(), numProducers);
	CHECK_EQ(pushFailures.load(), 0);
	CHECK_EQ(probe.processed.load(), numProducers * messagesPerProducer);
	CHECK_EQ(probe.destroyed.load(), numProducers * messagesPerProducer);
}
