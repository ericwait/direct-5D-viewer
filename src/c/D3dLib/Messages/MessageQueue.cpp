#include "Messages/MessageQueue.h"
#include "Global/Defines.h"

#include <utility>


MessageQueue::MessageQueue(bool waitAllowed)
	: queueOpen(false), waitAllowed(waitAllowed), failed(false), inFlight(0)
{
}

MessageQueue::~MessageQueue()
{
	clear();
}

void MessageQueue::setWakeCallback(std::function<void()> cb)
{
	// Swap under the lock, but let the previous callback (and whatever it
	// captured) be destroyed after the lock is released.
	{
		std::lock_guard<std::mutex> lock(mutex);
		onWake.swap(cb);
	}
}

std::function<void()> MessageQueue::copyWakeCallback() const
{
	std::lock_guard<std::mutex> lock(mutex);
	return onWake;
}

void MessageQueue::open()
{
	std::function<void()> wake;
	{
		std::lock_guard<std::mutex> lock(mutex);
		queueOpen = true;
		failed = false;
		wake = onWake;
	}

	if ( wake )
		wake();
}

void MessageQueue::close()
{
	std::function<void()> wake;
	{
		std::lock_guard<std::mutex> lock(mutex);
		queueOpen = false;
		wake = onWake;
		while ( !messages.empty() )
		{
			Message* nextMessage = messages.front();
			messages.pop();
			delete nextMessage;
		}
	}

	cv.notify_all();

	if ( wake )
		wake();
}

bool MessageQueue::pushMessage(Message* newMessage, bool forceWait)
{
	std::function<void()> wake;
	bool wasOpen = false;
	{
		std::lock_guard<std::mutex> lock(mutex);

		failed = false;
		messages.push(newMessage);

		wasOpen = queueOpen;
		wake = onWake;
	}

	// Never invoked while holding the lock: the callback may re-enter the queue
	if ( wake )
		wake();

	if ( !wasOpen )
		return false;

	if ( waitAllowed && forceWait )
	{
		// The predicate covers a message that was already processed (or a queue
		// that was closed) while the lock was released above.
		std::unique_lock<std::mutex> lock(mutex);
		cv.wait(lock, [this]() {
			return failed || !queueOpen || (messages.empty() && inFlight == 0);
		});
	}

	return true;
}

bool MessageQueue::processNext(ViewerContext& ctx)
{
	Message* nextMessage = NULL;
	{
		std::lock_guard<std::mutex> lock(mutex);
		if ( messages.empty() )
			return true;

		nextMessage = messages.front();
		messages.pop();
		++inFlight;
	}

	bool success = true;
	if ( nextMessage )
		success = nextMessage->process(ctx);

	SAFE_DELETE(nextMessage);

	{
		std::lock_guard<std::mutex> lock(mutex);
		--inFlight;
		if ( !success )
			failed = true;
	}

	cv.notify_all();
	return success;
}

size_t MessageQueue::getNumMessages() const
{
	std::lock_guard<std::mutex> lock(mutex);
	return messages.size();
}

void MessageQueue::clear()
{
	{
		std::lock_guard<std::mutex> lock(mutex);
		while ( !messages.empty() )
		{
			Message* nextMessage = messages.front();
			messages.pop();

			delete nextMessage;
		}
	}
	cv.notify_all();
}

