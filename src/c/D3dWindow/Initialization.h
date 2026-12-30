////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#pragma once
#include <Windows.h>

#include <string>

// Implemented in Initialization.cpp
extern HWND gWindowHandle;

HRESULT windowInit(HINSTANCE hInstance,int nCmdShow,std::string rootDir);
extern const TCHAR szWndClassName[];