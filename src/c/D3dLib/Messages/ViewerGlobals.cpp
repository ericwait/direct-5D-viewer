////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#include "Global/Vec.h"
#include "Global/Globals.h"
#include "Global/ErrorMsg.h"
#include "Messages/MessageQueue.h"
#include "Messages/LoadData.h"

#include <Windows.h>

#include <set>

DWORD threadID;
HANDLE gTermEvent = NULL;
std::atomic<bool> gRendererInit(false);

bool registerExitFunction = false;
HANDLE messageLoopHandle = NULL;

ReturnQueue gMsgQueueToMex;
MessageQueue gMsgQueueToDirectX(true);
