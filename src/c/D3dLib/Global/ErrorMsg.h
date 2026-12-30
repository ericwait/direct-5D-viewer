#pragma once

#include <string>
#include <Windows.h>

class ViewerContext;

// Report an error to the client of a specific viewer. ctx may be either a
// ViewerContext& or a ViewerContext* (a null pointer drops the message).
#define sendErrMessage(ctx, ans) { errMessage((ctx), (ans), __FILE__, __LINE__); }
#define sendHrErrMessage(ctx, ans) { hrErrMessage((ctx), (ans), __FILE__, __LINE__); }

void errMessage(ViewerContext& ctx, const std::string& message, const char* file, int line);
void errMessage(ViewerContext* ctx, const std::string& message, const char* file, int line);
void hrErrMessage(ViewerContext& ctx, HRESULT hr, const char* file, int line);
void hrErrMessage(ViewerContext* ctx, HRESULT hr, const char* file, int line);
