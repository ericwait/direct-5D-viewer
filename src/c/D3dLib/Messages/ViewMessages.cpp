#include "Messages/ViewMessages.h"
#include "MessageHelpers.h"

#include "Global/ViewerContext.h"
#include "Global/Defines.h"
#include "D3d/Camera.h"
#include "D3d/SceneNode.h"
#include "D3d/VolumeInfo.h"

#include "D3d/EigenHelpers.h"

#include <cmath>


bool MessageSetDpiScale::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	ctx.renderer->setDpiScale(scale, TargetChains::Screen);
	ctx.renderer->forceUpdate();

	return true;
}



bool MessageResetView::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	ctx.renderer->resetRootWorldTransform();
	ctx.cameraDefaultMesh->resetCamera();

	return true;
}



bool MessageSetViewOrigin::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	VolumeInfo* info = ctx.renderer->getVolumeInfo();

	info->imageToModelSpace(origin.e, 1);
	ctx.renderer->setWorldOrigin(origin);

	return true;
}



bool MessageSetViewRotation::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	double radians = angle / 180.0 * M_PI;

	Eigen::Affine3f applyRot = RotationTransform(radians, Eigen::Vector3f(axis.e[0], axis.e[1], axis.e[2]));

	// Rotate about the view (camera) axes: applied after the current world rotation
	ctx.renderer->setWorldRotation(applyRot.matrix() * ctx.renderer->getRootWorldRotation());

	return true;
}



bool MessageSetWorldRotation::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	double radians = angle / 180.0 * M_PI;

	Eigen::Affine3f applyRot = RotationTransform(radians, Eigen::Vector3f(axis.e[0], axis.e[1], axis.e[2]));

	// Rotate about the world (data) axes: applied before the current world rotation
	ctx.renderer->setWorldRotation(ctx.renderer->getRootWorldRotation() * applyRot.matrix());

	return true;
}



bool MessageSetFrontClipPlane::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	ctx.renderer->FrontClipPos(clipDistance);

	return true;
}



bool MessageSetWindowSize::process(ViewerContext& ctx)
{
	// A viewer without a window (headless/offscreen) simply ignores the request
	if ( ctx.onSetWindowSize )
		ctx.onSetWindowSize(width, height);

	return true;
}



bool MessageShowFrame::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	ctx.renderer->setFrameNumOn(visible);

	return true;
}



bool MessageShowLabels::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	ctx.renderer->setLabels(visible);

	return true;
}



bool MessageShowScale::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	ctx.renderer->setscaleBarOn(visible);

	return true;
}



bool MessageSetBackgroundColor::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	ctx.renderer->setBackgroundColor(color);
	return true;
}

bool MessageSetBorderColor::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	ctx.renderer->setBorderColor(color);
	return true;
}



bool MessageSetObjectColor::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	setObjectTypeColor(ctx, type, color, 1.0f);
	return true;
}



bool MessageMoveCamera::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	ctx.cameraDefaultMesh->move(delta);

	return true;
}



void MessageShowPolys::setPoly(int index)
{
	indices.insert(index);
}

bool MessageShowPolys::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	// Show/hide all polygons if the list is empty
	if ( indices.empty() )
	{
		setObjectTypeVisibility(ctx, GraphicObjectTypes::Polygons, visible);
	}
	else
	{
		for ( auto it : indices )
		{
			GraphicObjectNode* node = ctx.renderer->findSceneObject(GraphicObjectTypes::Polygons, it);
			if ( node )
				node->setRenderable(visible);
		}
	}

	return true;
}



bool MessageShowObjectType::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	setObjectTypeVisibility(ctx, type, visible);

	return true;
}



bool MessageSetPolyWireframe::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	setObjectWireframe(ctx, GraphicObjectTypes::Polygons, wireframe);

	return true;
}



bool MessageSetPolyLighting::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	setObjectLighting(ctx, GraphicObjectTypes::Polygons, lightingOn);

	return true;
}



void MessageUpdateTransferFcn::setTransferFcn(Vec<float> transferFcnIn)
{
	transferFcn = transferFcnIn;
}

void MessageUpdateTransferFcn::setRange(Vec<float> rangeIn)
{
	range = rangeIn;
}

void MessageUpdateTransferFcn::setColor(Vec<float> colorIn, float alphaIn)
{
	color = colorIn;
	alpha = alphaIn;
}

bool MessageUpdateTransferFcn::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	VolumeInfo* info = ctx.renderer->getVolumeInfo();
	if ( !info )
		return false;

	std::shared_ptr<VolumeParams> sharedParams = info->getParams(type);
	if ( !sharedParams )
		return false;

	sharedParams->setTransferFunction(channel, transferFcn);
	sharedParams->setRange(channel, range);
	sharedParams->setColor(channel, color, alpha);

	return true;
}



bool MessageSetTextureLighting::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	VolumeInfo* info = ctx.renderer->getVolumeInfo();
	if ( !info )
		return false;

	std::shared_ptr<VolumeParams> sharedParams = info->getParams(type);
	if ( !sharedParams )
		return false;

	sharedParams->setLightOn(lightingOn);

	return true;
}



bool MessageSetTextureAttenuation::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	VolumeInfo* info = ctx.renderer->getVolumeInfo();
	if ( !info )
		return false;

	std::shared_ptr<VolumeParams> sharedParams = info->getParams(type);
	if ( !sharedParams )
		return false;

	sharedParams->setAttenuationOn(attenuate);

	return true;
}
