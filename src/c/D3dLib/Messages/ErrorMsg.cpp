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

void hrErrMessage(ViewerContext& ctx, long code, const char* file, int line)
{
	ctx.addHrErrorMessage(code, file, line);
}

void hrErrMessage(ViewerContext* ctx, long code, const char* file, int line)
{
	if ( ctx != nullptr )
		ctx->addHrErrorMessage(code, file, line);
}
