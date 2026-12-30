////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#include "Messages/ReturnQueue.h"
#include "comdef.h"
#include <stdexcept>

ReturnQueue::ReturnQueue()
	: validQueue(true), errorExist(false), loadDone(false)
{
}

ReturnQueue::~ReturnQueue()
{
}

size_t ReturnQueue::size() const
{
	std::lock_guard<std::mutex> lock(queueMutex);
	return messages.size();
}

bool ReturnQueue::isempty() const
{
	std::lock_guard<std::mutex> lock(queueMutex);
	return messages.empty();
}

bool ReturnQueue::hasError() const
{
	std::lock_guard<std::mutex> lock(queueMutex);
	return errorExist;
}

bool ReturnQueue::doneLoading() const
{
	std::lock_guard<std::mutex> lock(queueMutex);
	return loadDone;
}

void ReturnQueue::clearLoadFlag()
{
	std::lock_guard<std::mutex> lock(queueMutex);
	loadDone = false;
}

RtnMessage ReturnQueue::getNextMessage()
{
	std::lock_guard<std::mutex> lock(queueMutex);
	RtnMessage msgOut;

	if (messages.empty())
	{
		msgOut.command = "null";
		msgOut.message = "";
		msgOut.val1 = 0.0;
	}
	else
	{
		msgOut = messages.front();
		messages.pop();
	}

	if (errorExist && msgOut.command != "error" && messages.empty())
		errorExist = false;

	return msgOut;
}


void ReturnQueue::addMessage(std::string command, double val)
{
	RtnMessage msgIn;
	msgIn.command = command;
	msgIn.message = "";
	msgIn.val1 = val;

	addMessage(msgIn);
}

void ReturnQueue::addMessage(std::string command, std::string message)
{
	RtnMessage msgIn;
	msgIn.command = command;
	msgIn.message = message;
	msgIn.val1 = 0.0;

	addMessage(msgIn);
}

void ReturnQueue::addMessage(std::string command, std::string message, double val)
{
	RtnMessage msgIn;
	msgIn.command = command;
	msgIn.message = message;
	msgIn.val1 = val;

	addMessage(msgIn);
}

void ReturnQueue::addMessage(RtnMessage message)
{
	std::lock_guard<std::mutex> lock(queueMutex);
	if (message.command == "loadDone")
	{
		loadDone = true;
		return;
	}

	messages.push(message);
}

void ReturnQueue::addMessage(std::string command,std::string message,double val1,double val2,unsigned char* aray)
{
	RtnMessage msg;
	msg.command = command;
	msg.message = message;
	msg.val1 = val1;
	msg.val2 = val2;
	msg.aray = (void*)aray;

	addMessage(msg);
}

void ReturnQueue::addErrorMessage(HRESULT hr)
{
	_com_error err(hr);
	LPCTSTR errMsg = err.ErrorMessage();

	RtnMessage msgIn;
	msgIn.command = "error";
	msgIn.message = errMsg;
	msgIn.val1 = hr;

	std::lock_guard<std::mutex> lock(queueMutex);
	messages.push(msgIn);
	errorExist = true;
}

void ReturnQueue::addErrorMessage(std::string message)
{
	RtnMessage msgIn;
	msgIn.command = "error";
	msgIn.message = message;
	msgIn.val1 = -1.0;

	std::lock_guard<std::mutex> lock(queueMutex);
	messages.push(msgIn);
	errorExist = true;
}

void ReturnQueue::clear()
{
	std::lock_guard<std::mutex> lock(queueMutex);
	while (!messages.empty())
	{
		messages.pop();
	}

	errorExist = false;
	loadDone = false;
}

std::vector<RtnMessage> ReturnQueue::flushQueue()
{
	std::lock_guard<std::mutex> lock(queueMutex);
	std::vector<RtnMessage> queueOut;
	if (messages.empty())
	{
		RtnMessage none;
		none.command = "null";
		none.message = "";
		none.val1 = -1;

		queueOut.push_back(none);
	}
	else
	{
		while (!messages.empty())
		{
			queueOut.push_back(messages.front());
			messages.pop();
		}
	}

	errorExist = false;

	return queueOut;
}
