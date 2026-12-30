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

class ViewerContext;

// Thread entry point / blocking run loop. lpParam is a WindowContext* (non-owning)
// that must stay alive, along with its ViewerContext, until this returns.
DWORD WINAPI messageLoop(LPVOID lpParam);
LRESULT CALLBACK wndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam);
HRESULT checkMessage(ViewerContext& viewer);
void ClientResize(HWND hWnd, int nWidth, int nHeight);