////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#pragma once
#include "Global/Color.h"
#include "Global/Vec.h"
#include "D3d/Renderer.h"
#include "D3d/Camera.h"
#include "D3d/SceneNode.h"

#include "Global/Defines.h"
#include "Messages/MessageQueue.h"
#include "Messages/ReturnQueue.h"

#include <atomic>
#include <Windows.h>

#undef max
#undef min

//Implemented in lever-3d_mex.cpp
extern HANDLE gTermEvent;
extern std::atomic<bool> gRendererInit;

//Implemented in Renderer.cpp
extern Renderer* gRenderer;
extern Camera* gCameraDefaultMesh;
extern OrthoCamera* gCameraWidget;
extern TextCamera* gCameraText;

//Implemented in Renderer.cpp
extern bool gUpdateShaders;
extern bool gPlay;
extern bool gRotate;
extern bool gCapture;
extern float gFramesPerSec;

// Global Queues
extern MessageQueue gMsgQueueToDirectX;
extern ReturnQueue gMsgQueueToMex;
