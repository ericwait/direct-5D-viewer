#include "Messages/AnimMessages.h"


bool MessageSetMovieFrame::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	ctx.renderer->setCurrentFrame(frame);

	return true;
}



bool MessageSetCapturePath::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	ctx.renderer->setCaptureFilePath(path);
	ctx.renderer->setCaptureFileName(filename);

	return true;
}


bool MessageSetCaptureSize::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	ctx.renderer->resizeViewPort(captureSize, TargetChains::Capture);

	return true;
}



bool MessageCaptureWindow::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	if ( outData != NULL )
	{
		Vec<size_t> dims;
		outData->data = ctx.renderer->captureWindow(dims);

		outData->width = dims.x;
		outData->height = dims.y;
	}
	else
		ctx.renderer->captureWindow(nullptr);

	return true;
}



bool MessageCaptureSpinMovie::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	ctx.renderer->resetRootWorldTransform();
	//ctx.cameraDefaultMesh->resetCamera();

	ctx.capture = true;
	ctx.rotate = true;

	return true;
}
