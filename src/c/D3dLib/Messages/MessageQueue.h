#pragma once

#include "Messages/Message.h"

#include <Windows.h>
#include <condition_variable>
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
	HANDLE getWakeEvent() const { return wakeEvent; }

	void clear();

private:
	mutable std::mutex mutex;
	std::condition_variable cv;
	HANDLE wakeEvent;

	bool queueOpen;
	bool waitAllowed;
	bool failed;
	size_t inFlight;

	std::queue<Message*> messages;
};