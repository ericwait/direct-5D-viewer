#pragma once

#include <string>

class ViewerContext;

// Report an error to the client of a specific viewer. ctx may be either a
// ViewerContext& or a ViewerContext* (a null pointer drops the message).
#define sendErrMessage(ctx, ans) { errMessage((ctx), (ans), __FILE__, __LINE__); }
#define sendHrErrMessage(ctx, ans) { hrErrMessage((ctx), (ans), __FILE__, __LINE__); }

void errMessage(ViewerContext& ctx, const std::string& message, const char* file, int line);
void errMessage(ViewerContext* ctx, const std::string& message, const char* file, int line);

// code is a platform error code (an HRESULT on Windows), passed as a plain long
// so this header needs no OS headers.
void hrErrMessage(ViewerContext& ctx, long code, const char* file, int line);
void hrErrMessage(ViewerContext* ctx, long code, const char* file, int line);
