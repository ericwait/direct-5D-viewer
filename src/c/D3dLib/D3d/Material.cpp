////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#include "D3d/Material.h"
#include "D3d/EigenHelpers.h"

Material::Material(Renderer* rendererIn)
	: renderer(rendererIn), shaderIdx(-1)
{
	setMaterialProps(false, CullMode::CullNone, true);
}

Material::Material(Renderer* rendererIn, std::shared_ptr<MaterialParameters> sharedParams)
	: renderer(rendererIn), shaderIdx(-1), params(sharedParams)
{
	setMaterialProps(false, CullMode::CullNone, true);
}

Material::~Material()
{
	renderer = NULL;
	shaderIdx = -1;
	wireframe = false;
}

void Material::attachTexture(int slot, std::shared_ptr<Texture> texture)
{
	// TODO: Should we throw this or just resize?
	if ( slot >= textures.size() )
	{
		char errBuf[256];
		snprintf(errBuf, sizeof(errBuf), "Cannot attach to slot %d, only %zu slots are declared for this material", slot, textures.size());

		throw std::runtime_error(errBuf);
	}

	textures[slot] = texture;
}

void Material::setWireframe(bool wireframe)
{
	this->wireframe = wireframe;

	updateRasterState();
}

void Material::setCullMode(CullMode cullMode)
{
	this->cullMode = cullMode;

	updateRasterState();
}

void Material::setShader(const std::string& shaderFile, const std::string& shaderFunction, const std::map<std::string,std::string>& variables)
{
	shaderIdx = renderer->registerPixelShader(shaderFile, shaderFunction, variables);
}

void Material::bindConstants()
{
	if ( params )
		params->setShaderResources();
}

void Material::bindTextures()
{
	std::vector<GpuSamplerHandle> samplers;
	std::vector<GpuTextureHandle> resources;

	// A slot with nothing attached binds empty handles (unbinding that slot)
	for ( int i=0; i < textures.size(); ++i )
	{
		samplers.push_back(textures[i] ? textures[i]->getSampler() : GpuSamplerHandle());
		resources.push_back(textures[i] ? textures[i]->getTexture() : GpuTextureHandle());
	}

	renderer->setPixelShaderTextures(0, (int)resources.size(), resources.data(), samplers.data());
}

void Material::setMaterialProps(bool wireframe, CullMode cullMode, bool depthTest)
{
	this->wireframe = wireframe;
	this->cullMode = cullMode;
	this->testDepth = depthTest;

	updateRasterState();
}

void Material::updateRasterState()
{
	rasterState	= renderer->getRasterizerState(wireframe, (GpuCullMode)cullMode);
	depthStencilState = renderer->getDepthStencilState(testDepth);
}



PolygonMaterial::PolygonMaterial(Renderer* rendererIn)
	: Material(rendererIn)
{
	params = std::make_shared<PolygonParams>(rendererIn);

	std::string root = renderer->getDllDir();
	setShader("StaticColorShader","StaticColorPS");
}

void PolygonMaterial::setColorModifier(Vec<float> colorMod, float alphaMod)
{
	static_cast<PolygonParams*>(params.get())->setColorModifier(colorMod, alphaMod);
}

void PolygonMaterial::setLightOn(bool on)
{
	static_cast<PolygonParams*>(params.get())->setLightOn(on);
}



TextMaterial::TextMaterial(Renderer* renderer)
	: Material(renderer)
{
	params = std::make_shared<DefaultParams>(renderer);
	textures.resize(1);

	setShader("TextShader", "TextQuadPS");
}



StaticVolumeTextureMaterial::StaticVolumeTextureMaterial(Renderer* rendererIn, int numChannelsIn, Vec<size_t> dims, std::shared_ptr<StaticVolumeParams> paramsIn)
	: Material(rendererIn, paramsIn), numChannels(numChannelsIn), dims(dims)
{
	setMaterialProps(false, CullMode::CullNone, true);
	
	textures.resize(numChannels);

	std::map<std::string, std::string> vars;
	vars["NUM_CHAN"] = std::to_string(numChannels);

	std::string root = renderer->getDllDir();
	setShader("ViewAlignedVolumePS", "ViewAlignedVolumePS", vars);
}

void StaticVolumeTextureMaterial::updateTransformParams(const Eigen::Matrix4f& localToWorld, const Eigen::Matrix4f& view, const Eigen::Matrix4f& projection)
{
	Eigen::Matrix4f handedCorrection;
	handedCorrection <<
		0.0f, 1.0f, 0.0f, 0.0f,
		1.0f, 0.0f, 0.0f, 0.0f,
		0.0f, 0.0f, 1.0f, 0.0f,
		0.0f, 0.0f, 0.0f, 1.0f;

	// Applied right-to-left: world -> local, swap x/y for the texture layout, then scale to one texel
	const Eigen::Matrix4f trans = scaling(1.0f/dims.x,1.0f/dims.y,1.0f/dims.z) * handedCorrection * localToWorld.inverse();

	const Eigen::Vector3f xVec = transformNormal(trans, Eigen::Vector3f::UnitX());
	const Eigen::Vector3f yVec = transformNormal(trans, Eigen::Vector3f::UnitY());
	const Eigen::Vector3f zVec = transformNormal(trans, Eigen::Vector3f::UnitZ());

	const Vec<float> xDir(xVec.x(),xVec.y(),xVec.z());
	const Vec<float> yDir(yVec.x(),yVec.y(),yVec.z());
	const Vec<float> zDir(zVec.x(),zVec.y(),zVec.z());

	typedParams<StaticVolumeParams>()->setGradientSampleDir(xDir,yDir,zDir);
}
