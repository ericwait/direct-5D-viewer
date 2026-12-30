#include "WindowMessages.h"
#include "Initialization.h"
#include "MessageProcessor.h"

bool MessageSetWindowSize::process()
{
	ClientResize(gWindowHandle, width, height);

	return true;
}
