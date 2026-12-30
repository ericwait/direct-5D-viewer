#include "Global/ErrorMsg.h"
#include "Global/ViewerContext.h"

void errMessage(ViewerContext& ctx, const std::string& message, const char* file, int line)
{
	ctx.addErrorMessage(message, file, line);
}

void errMessage(ViewerContext* ctx, const std::string& message, const char* file, int line)
{
	if ( ctx != nullptr )
		ctx->addErrorMessage(message, file, line);
}

void hrErrMessage(ViewerContext& ctx, HRESULT hr, const char* file, int line)
{
	ctx.addHrErrorMessage(hr, file, line);
}

void hrErrMessage(ViewerContext* ctx, HRESULT hr, const char* file, int line)
{
	if ( ctx != nullptr )
		ctx->addHrErrorMessage(hr, file, line);
}
