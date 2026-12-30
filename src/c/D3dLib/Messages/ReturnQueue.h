////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#pragma once
#include <mutex>
#include <queue>
#include <vector>
#include <string>

class RtnMessage
{
public:
	RtnMessage()
	{
		command = "";
		message = "";
		val1 = 0;
		val2 = 0;
		aray = nullptr;
	}


	std::string command;
	std::string message;
	double val1;
	double val2;
	void* aray;
};

class ReturnQueue
{
public:
	ReturnQueue();
	~ReturnQueue();

	RtnMessage getNextMessage();
	void addMessage(std::string command, double val);
	void addMessage(std::string command, std::string message);
	void addMessage(std::string command, std::string message, double val);
	void addMessage(std::string command,std::string message,double val1,double val2,unsigned char* aray);
	// code is reported to the client as the error's numeric value (val1)
	void addErrorMessage(const std::string& message, double code = -1.0);
	size_t size() const;
	bool isempty() const;
	bool hasError() const;
	bool doneLoading() const;
	void clearLoadFlag();
	void clear();
	std::vector<RtnMessage> flushQueue();

private:
	void addMessage(RtnMessage message);
	bool validQueue;
	bool errorExist;
	bool loadDone;
	mutable std::mutex queueMutex;
	std::queue<RtnMessage> messages;
};
