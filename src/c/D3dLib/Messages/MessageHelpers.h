#pragma once

#include "D3d/Renderer.h"

class ViewerContext;

// A few helper functions that Messages and MessageProcessor use
void setObjectTypeVisibility(ViewerContext& ctx, GraphicObjectTypes type, bool visible);
void setObjectTypeColor(ViewerContext& ctx, GraphicObjectTypes type, Vec<float> color, float alpha);
void setObjectWireframe(ViewerContext& ctx, GraphicObjectTypes type, bool wireframe);
void setObjectLighting(ViewerContext& ctx, GraphicObjectTypes type, bool lightingOn);