#include "MexCommand.h"
#include "MexSession.h"
#include "Threads.h"

#include "Messages/LoadMessages.h"

void MexClose::execute(int nlhs, mxArray* plhs[], int nrhs, const mxArray* prhs[]) const
{
	getMexSession().viewer->msgQueueToDirectX.pushMessage(new MessageClose(), true);

	cleanUp();

	getMexSession().viewer->msgQueueToMex.clear();
	getMexSession().viewer->msgQueueToDirectX.clear();
}

std::string MexClose::check(int nlhs, mxArray* plhs[], int nrhs, const mxArray* prhs[]) const
{
	return "";
}

void MexClose::usage(std::vector<std::string>& outArgs, std::vector<std::string>& inArgs) const
{
}

void MexClose::help(std::vector<std::string>& helpLines) const
{
	helpLines.push_back("Will close the DirectX viewer.");
}