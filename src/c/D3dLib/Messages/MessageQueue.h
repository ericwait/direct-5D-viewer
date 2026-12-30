#pragma once

#include "Messages/Message.h"

#include <condition_variable>
#include <cstddef>
#include <functional>
#include <mutex>
#include <queue>

class MessageQueue
{
public:
	MessageQueue(bool waitAllowed);
	~MessageQueue();

	void open();
	void close();

	bool pushMessage(Message* message, bool forceWait = false);
	bool processNext(ViewerContext& ctx);

	size_t getNumMessages() const;

	// Optional notification that the consumer should wake up and look at the
	// queue: invoked after open(), close() and every pushMessage(), on the
	// calling thread. Pass nullptr to remove it.
	//
	// The callback is copied under the queue lock and the copy is invoked with
	// the lock released, so it may freely call back into this queue. The flip
	// side is that an invocation already in flight on another thread can still
	// run just after setWakeCallback() returns; anything the callback captures
	// must stay valid for that long (e.g. capture shared ownership).
	void setWakeCallback(std::function<void()> cb);

	void clear();

private:
	std::function<void()> copyWakeCallback() const;

	mutable std::mutex mutex;
	std::condition_variable cv;
	std::function<void()> onWake;

	bool queueOpen;
	bool waitAllowed;
	bool failed;
	size_t inFlight;

	std::queue<Message*> messages;
};
