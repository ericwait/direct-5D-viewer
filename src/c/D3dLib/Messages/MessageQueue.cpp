#include "Messages/MessageQueue.h"
#include "Global/Defines.h"

#include "comdef.h"

#include <string>
#include <iostream>
#include <thread>


MessageQueue::MessageQueue(bool waitAllowed)
	: wakeEvent(NULL), queueOpen(false), waitAllowed(waitAllowed), failed(false), inFlight(0)
{
	wakeEvent = CreateEvent(NULL, FALSE, FALSE, NULL);
}

MessageQueue::~MessageQueue()
{
	clear();

	if (wakeEvent != NULL)
	{
		CloseHandle(wakeEvent);
		wakeEvent = NULL;
	}
}

void MessageQueue::open()
{
	{
		std::lock_guard<std::mutex> lock(mutex);
		queueOpen = true;
		failed = false;
	}
	if (wakeEvent != NULL)
		SetEvent(wakeEvent);
}

void MessageQueue::close()
{
	{
		std::lock_guard<std::mutex> lock(mutex);
		queueOpen = false;
		while ( !messages.empty() )
		{
			Message* nextMessage = messages.front();
			messages.pop();
			delete nextMessage;
		}
	}
	if (wakeEvent != NULL)
		SetEvent(wakeEvent);
	cv.notify_all();
}

bool MessageQueue::pushMessage(Message* newMessage, bool forceWait)
{
	std::unique_lock<std::mutex> lock(mutex);

	failed = false;
	messages.push(newMessage);

	if (wakeEvent != NULL)
		SetEvent(wakeEvent);

	if ( !queueOpen )
		return false;

	if ( waitAllowed && forceWait )
	{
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

