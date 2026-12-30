#include "Messages/RenderMessages.h"

#include "Global/ViewerContext.h"
#include "Global/Defines.h"
#include "D3d/Camera.h"
#include "D3d/SceneNode.h"

bool MessageUpdateRender::process(ViewerContext& ctx)
{
	if ( !ctx.renderer )
		return false;

	ctx.renderer->forceUpdate();

	return true;
}