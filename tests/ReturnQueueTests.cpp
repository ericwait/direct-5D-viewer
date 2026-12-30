////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#include "TestFramework.h"

#include "Messages/ReturnQueue.h"

#include <atomic>
#include <string>
#include <thread>
#include <vector>

// Every test uses its own local ReturnQueue; no shared queue instance is ever
// touched.

TEST_CASE(ReturnQueue, DefaultStateIsEmptyAndClean)
{
	ReturnQueue queue;

	CHECK(queue.isempty());
	CHECK_EQ(queue.size(), size_t(0));
	CHECK(!queue.hasError());
	CHECK(!queue.doneLoading());

	// Reading an empty queue yields the "null" sentinel and changes nothing
	const RtnMessage none = queue.getNextMessage();
	CHECK_EQ(none.command, std::string("null"));
	CHECK_EQ(none.message, std::string(""));
	CHECK_EQ(none.val1, 0.0);
	CHECK(none.aray == nullptr);

	CHECK(queue.isempty());
	CHECK(!queue.hasError());
}

TEST_CASE(ReturnQueue, MessagesComeBackInFifoOrderWithPayload)
{
	ReturnQueue queue;
	unsigned char pixels[4] = {1, 2, 3, 4};

	queue.addMessage("frame", 12.0);
	queue.addMessage("status", "ready");
	queue.addMessage("select", "cell", 7.0);
	queue.addMessage("capture", "image", 640.0, 480.0, pixels);

	CHECK(!queue.isempty());
	CHECK_EQ(queue.size(), size_t(4));

	RtnMessage msg = queue.getNextMessage();
	CHECK_EQ(msg.command, std::string("frame"));
	CHECK_EQ(msg.message, std::string(""));
	CHECK_EQ(msg.val1, 12.0);

	msg = queue.getNextMessage();
	CHECK_EQ(msg.command, std::string("status"));
	CHECK_EQ(msg.message, std::string("ready"));
	CHECK_EQ(msg.val1, 0.0);

	msg = queue.getNextMessage();
	CHECK_EQ(msg.command, std::string("select"));
	CHECK_EQ(msg.message, std::string("cell"));
	CHECK_EQ(msg.val1, 7.0);

	msg = queue.getNextMessage();
	CHECK_EQ(msg.command, std::string("capture"));
	CHECK_EQ(msg.message, std::string("image"));
	CHECK_EQ(msg.val1, 640.0);
	CHECK_EQ(msg.val2, 480.0);
	CHECK(msg.aray == pixels);

	CHECK(queue.isempty());
	CHECK_EQ(queue.getNextMessage().command, std::string("null"));
}

TEST_CASE(ReturnQueue, LoadDoneSetsFlagInsteadOfQueueing)
{
	ReturnQueue queue;

	queue.addMessage("loadDone", 0.0);

	// The flag is raised and the message itself is swallowed
	CHECK(queue.doneLoading());
	CHECK(queue.isempty());
	CHECK_EQ(queue.size(), size_t(0));

	// Reading the (empty) queue does not consume the flag
	CHECK_EQ(queue.getNextMessage().command, std::string("null"));
	CHECK(queue.doneLoading());

	queue.clearLoadFlag();
	CHECK(!queue.doneLoading());

	// Every addMessage overload routes through the same check
	queue.addMessage("loadDone", "texture");
	CHECK(queue.doneLoading());
	queue.clearLoadFlag();

	queue.addMessage("loadDone", "texture", 1.0);
	CHECK(queue.doneLoading());
	queue.clearLoadFlag();

	// Other commands never raise it, and clearLoadFlag() leaves queued messages alone
	queue.addMessage("loadStarted", 0.0);
	CHECK(!queue.doneLoading());
	queue.addMessage("loadDone", 0.0);
	queue.clearLoadFlag();
	CHECK_EQ(queue.size(), size_t(1));
	CHECK_EQ(queue.getNextMessage().command, std::string("loadStarted"));
}

// Regression: clear() used to empty the queue but leave errorExist set, so
// hasError() kept reporting an error that no longer existed.
TEST_CASE(ReturnQueue, ClearResetsErrorState)
{
	ReturnQueue queue;

	queue.addMessage("frame", 1.0);
	queue.addErrorMessage("shader failed to compile");
	queue.addMessage("loadDone", 0.0);

	CHECK(queue.hasError());
	CHECK(queue.doneLoading());
	CHECK_EQ(queue.size(), size_t(2));

	queue.clear();

	CHECK(!queue.hasError());
	CHECK(!queue.doneLoading());
	CHECK(queue.isempty());
	CHECK_EQ(queue.size(), size_t(0));

	// The queue is fully reusable and a new error is reported afresh
	queue.addMessage("frame", 2.0);
	CHECK(!queue.hasError());
	queue.addErrorMessage("second failure");
	CHECK(queue.hasError());

	queue.clear();
	CHECK(!queue.hasError());
}

TEST_CASE(ReturnQueue, ErrorMessagesCarryTextAndCode)
{
	ReturnQueue queue;

	queue.addErrorMessage("bad texture");
	CHECK(queue.hasError());
	CHECK_EQ(queue.size(), size_t(1));

	RtnMessage msg = queue.getNextMessage();
	CHECK_EQ(msg.command, std::string("error"));
	CHECK_EQ(msg.message, std::string("bad texture"));
	CHECK_EQ(msg.val1, -1.0);

	// An explicit code is reported alongside the text
	queue.clear();
	const double outOfMemory = -2147024882.0;	// E_OUTOFMEMORY as a plain number
	queue.addErrorMessage(std::string("out of memory"), outOfMemory);
	CHECK(queue.hasError());

	msg = queue.getNextMessage();
	CHECK_EQ(msg.command, std::string("error"));
	CHECK_EQ(msg.message, std::string("out of memory"));
	CHECK_EQ(msg.val1, outOfMemory);

	// A string literal with a code resolves to the same overload
	queue.addErrorMessage("device lost", 7.0);
	msg = queue.getNextMessage();
	CHECK_EQ(msg.message, std::string("device lost"));
	CHECK_EQ(msg.val1, 7.0);
}

TEST_CASE(ReturnQueue, ErrorFlagPersistsUntilQueueDrainsPastError)
{
	ReturnQueue queue;

	queue.addMessage("frame", 1.0);
	queue.addErrorMessage("boom");

	// Reading the message ahead of the error keeps the error pending
	CHECK_EQ(queue.getNextMessage().command, std::string("frame"));
	CHECK(queue.hasError());

	// Reading the error itself still reports it to the caller
	CHECK_EQ(queue.getNextMessage().command, std::string("error"));
	CHECK(queue.hasError());

	// Once the queue is read past the error, the flag drops
	CHECK_EQ(queue.getNextMessage().command, std::string("null"));
	CHECK(!queue.hasError());
}

TEST_CASE(ReturnQueue, FlushQueueReturnsEverythingInOrder)
{
	ReturnQueue queue;

	queue.addMessage("a", 1.0);
	queue.addErrorMessage("b failed");
	queue.addMessage("c", "text", 3.0);
	queue.addMessage("loadDone", 0.0);

	const std::vector<RtnMessage> flushed = queue.flushQueue();

	REQUIRE(flushed.size() == 3);
	CHECK_EQ(flushed[0].command, std::string("a"));
	CHECK_EQ(flushed[0].val1, 1.0);
	CHECK_EQ(flushed[1].command, std::string("error"));
	CHECK_EQ(flushed[1].message, std::string("b failed"));
	CHECK_EQ(flushed[2].command, std::string("c"));
	CHECK_EQ(flushed[2].message, std::string("text"));
	CHECK_EQ(flushed[2].val1, 3.0);

	// Flushing hands the error to the caller, so it is no longer pending...
	CHECK(queue.isempty());
	CHECK(!queue.hasError());
	// ...but the load flag is independent of the message stream
	CHECK(queue.doneLoading());
}

TEST_CASE(ReturnQueue, FlushQueueOnEmptyQueueReturnsNullSentinel)
{
	ReturnQueue queue;

	const std::vector<RtnMessage> flushed = queue.flushQueue();

	REQUIRE(flushed.size() == 1);
	CHECK_EQ(flushed[0].command, std::string("null"));
	CHECK_EQ(flushed[0].message, std::string(""));
	CHECK_EQ(flushed[0].val1, -1.0);

	// The sentinel is not left behind in the queue
	CHECK(queue.isempty());
	CHECK_EQ(queue.size(), size_t(0));
}

TEST_CASE(ReturnQueue, ConcurrentProducersAndConsumersLoseNothing)
{
	const int numProducers = 4;
	const int numConsumers = 3;
	const int messagesPerProducer = 2000;
	const int totalMessages = numProducers * messagesPerProducer;

	ReturnQueue queue;

	std::atomic<int> received{0};
	std::atomic<int> orderViolations{0};
	std::atomic<int> malformed{0};

	std::vector<std::thread> threads;

	for ( int p = 0; p < numProducers; ++p )
	{
		threads.emplace_back([&queue, p, messagesPerProducer]()
		{
			// command = producer id, val1 = per-producer sequence number
			const std::string producerName = std::to_string(p);
			for ( int i = 0; i < messagesPerProducer; ++i )
				queue.addMessage(producerName, "payload", static_cast<double>(i));
		});
	}

	for ( int c = 0; c < numConsumers; ++c )
	{
		threads.emplace_back([&, numProducers, totalMessages]()
		{
			// Any single consumer must see each producer's messages in increasing order
			std::vector<double> lastSeen(numProducers, -1.0);

			while ( received < totalMessages )
			{
				const RtnMessage msg = queue.getNextMessage();
				if ( msg.command == "null" )
				{
					std::this_thread::yield();
					continue;
				}

				const int producer = (msg.command.size() == 1) ? (msg.command[0] - '0') : -1;
				if ( producer < 0 || producer >= numProducers || msg.message != "payload" )
				{
					++malformed;
				}
				else
				{
					if ( msg.val1 <= lastSeen[producer] )
						++orderViolations;

					lastSeen[producer] = msg.val1;
				}

				++received;
			}
		});
	}

	// Exercise the read-only accessors while the queue is being hammered
	size_t maxObserved = 0;
	while ( received < totalMessages )
	{
		const size_t observed = queue.size();
		if ( observed > maxObserved )
			maxObserved = observed;

		CHECK(!queue.hasError());
		CHECK(!queue.doneLoading());
		std::this_thread::yield();
	}

	for ( std::thread& thread : threads )
		thread.join();

	CHECK_EQ(received.load(), totalMessages);
	CHECK_EQ(malformed.load(), 0);
	CHECK_EQ(orderViolations.load(), 0);
	CHECK(maxObserved <= size_t(totalMessages));
	CHECK(queue.isempty());
}

TEST_CASE(ReturnQueue, ConcurrentErrorsAndFlushesStayConsistent)
{
	const int numProducers = 4;
	const int messagesPerProducer = 1000;

	ReturnQueue queue;
	std::atomic<int> producersDone{0};

	std::vector<std::thread> producers;
	for ( int p = 0; p < numProducers; ++p )
	{
		producers.emplace_back([&]()
		{
			for ( int i = 0; i < messagesPerProducer; ++i )
			{
				if ( i % 2 == 0 )
					queue.addErrorMessage("err");
				else
					queue.addMessage("ok", 1.0);
			}

			++producersDone;
		});
	}

	// Flush concurrently; count only real messages (not the empty-queue sentinel)
	int numErrors = 0;
	int numOk = 0;
	int numOther = 0;
	const auto tally = [&](const std::vector<RtnMessage>& batch)
	{
		for ( const RtnMessage& msg : batch )
		{
			if ( msg.command == "error" && msg.message == "err" )
				++numErrors;
			else if ( msg.command == "ok" && msg.val1 == 1.0 )
				++numOk;
			else if ( msg.command != "null" )
				++numOther;
		}
	};

	while ( producersDone < numProducers )
		tally(queue.flushQueue());

	for ( std::thread& producer : producers )
		producer.join();

	tally(queue.flushQueue());

	CHECK_EQ(numErrors, numProducers * messagesPerProducer / 2);
	CHECK_EQ(numOk, numProducers * messagesPerProducer / 2);
	CHECK_EQ(numOther, 0);
	CHECK(queue.isempty());
	CHECK(!queue.hasError());
}
