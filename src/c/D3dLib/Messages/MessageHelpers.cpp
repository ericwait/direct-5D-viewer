#include "Messages/MessageHelpers.h"

#include "Global/ViewerContext.h"
#include "Global/Defines.h"
#include "D3d/Camera.h"
#include "D3d/SceneNode.h"

// Called from mex messages and from window proc
void setObjectTypeVisibility(ViewerContext& ctx, GraphicObjectTypes type, bool visible)
{
	if ( !ctx.renderer )
		return;

	for ( auto& itr : ctx.renderer->allSceneObjects(type) )
		itr.second->setRenderable(visible);
}

void setObjectTypeColor(ViewerContext& ctx, GraphicObjectTypes type, Vec<float> color, float alpha)
{
	if ( !ctx.renderer )
		return;

	for ( auto& itr : ctx.renderer->allSceneObjects(type) )
		itr.second->setColor(color, alpha);
}

void setObjectWireframe(ViewerContext& ctx, GraphicObjectTypes type, bool wireframe)
{
	if ( !ctx.renderer )
		return;

	for ( auto& itr : ctx.renderer->allSceneObjects(type) )
		itr.second->setWireframe(wireframe);
}

void setObjectLighting(ViewerContext& ctx, GraphicObjectTypes type, bool lightingOn)
{
	if ( !ctx.renderer )
		return;

	for ( auto& itr : ctx.renderer->allSceneObjects(type) )
		itr.second->setLightOn(lightingOn);
}
