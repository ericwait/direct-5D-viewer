////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#pragma once
#include "Global/Vec.h"
#include "D3d/Renderer.h"

#include "D3d/MaterialParams.h"
#include "D3d/Texture.h"
#include "Rhi/GpuTypes.h"

#include <Eigen/Dense>
#include <memory>

class Material
{
	typedef void ParamType;

public:
	// Values match GpuCullMode
	enum CullMode
	{
		CullNone = 1,
		CullFront = 2,
		CullBack = 3
	};

	friend class Renderer;
	virtual ~Material();


	void attachTexture(int slot, std::shared_ptr<Texture> texture);


	// Return generalized material parameter structure
	MaterialParameters* getParams(){return params.get();}

	// Return requested material parameters type
	template<class T> T* typedParams(){return dynamic_cast<T*>(params.get());}

	void setWireframe(bool wireframe);
	void setCullMode(CullMode cullMode);

	virtual void setColor(Vec<float> color, float alpha){}
	virtual Eigen::Vector4f getColor(){return Eigen::Vector4f(0.0f,0.0f,0.0f,0.0f);}

	// Overloaded to potentially pass transform related variables to the pixel shader
	virtual void updateTransformParams(const Eigen::Matrix4f& localToWorld, const Eigen::Matrix4f& view, const Eigen::Matrix4f& projection){}

protected:
	Material(){}
	Material(Renderer* rendererIn);
	Material(Renderer* rendererIn, std::shared_ptr<MaterialParameters> sharedParams);

	void setShader(const std::string& shaderFile, const std::string& shaderFunction, const std::map<std::string,std::string>& variables = std::map<std::string,std::string>());
	void bindConstants();
	void bindTextures();

	void setMaterialProps(bool wireframe, CullMode cullMode, bool depthTest);

	Renderer* renderer;

	// We use a ref count so that parameters can be shared across materials
	std::shared_ptr<MaterialParameters> params;

	// Shared texture references list
	std::vector<std::shared_ptr<Texture>> textures;

private:
	void updateRasterState();

	CullMode cullMode;
	bool wireframe;
	bool testDepth;

	int shaderIdx;

	// Cached pipeline states, owned by the GPU device
	GpuRasterStateHandle rasterState;
	GpuDepthStateHandle depthStencilState;
};


class PolygonMaterial : public Material
{
	typedef PolygonParams ParamType;
public:
	PolygonMaterial(Renderer* renderer);

	void setColorModifier(Vec<float> colorMod, float alphaMod);

	void setLightOn(bool on);
private:
	PolygonMaterial(){}
};


class TextMaterial : public Material
{
	typedef DefaultParams ParamType;
public:
	TextMaterial(Renderer* renderer);
};


class StaticVolumeTextureMaterial : public Material
{
	typedef StaticVolumeParams ParamType;

	friend class VolumeInfo;

public:
	StaticVolumeTextureMaterial(Renderer* rendererIn, int numChannelsIn, Vec<size_t> dims, std::shared_ptr<StaticVolumeParams> paramsIn);

	// Overloaded to potentially pass transform related variables to the pixel shader
	virtual void updateTransformParams(const Eigen::Matrix4f& localToWorld, const Eigen::Matrix4f& view, const Eigen::Matrix4f& projection);

private:
	StaticVolumeTextureMaterial(){};

	int numChannels;
	Vec<size_t> dims;
};
