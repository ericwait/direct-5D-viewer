#pragma once
#include "D3d/Renderer.h"
#include "Rhi/GpuTypes.h"

#include <Eigen/Dense>

#include <unordered_map>

class Material;

// Shader parameters are packed as HLSL float4 values
static_assert(sizeof(Eigen::Vector4f) == 16);

class MaterialParameters
{
	typedef unsigned char byte;

	class Param
	{
	public:
		Param(){};
		Param(const std::string& type, size_t offset, size_t size, const std::string& desc = "")
			: type(type), byteOffset(offset), byteSize(size), desc(desc)
		{}

		size_t size(){return byteSize;}
		template<typename T> T* getPtr(void* base){return ((T*) (((byte*) base) + byteOffset));}

	private:
		size_t byteSize;
		size_t byteOffset;

		std::string type;
		std::string desc;
	};

public:
	friend class Renderer;
	friend class Material;
	virtual ~MaterialParameters();

	virtual Eigen::Vector4f getColor(){return Eigen::Vector4f(0.0f,0.0f,0.0f,0.0f);}

	void setLightOn(bool on);
	void setAttenuationOn(bool on);

	// Get a pointer for arrays
	template<typename T> T* ptr(const std::string& name){return getPtr<T>(name);}
	// Get a reference for single types
	template<typename T> T& ref(const std::string& name){return getRef<T>(name);}

private:
	// Disable creation of this without a renderer (force children to initialize properly)
	MaterialParameters(){};

protected:
	MaterialParameters(Renderer* rendererIn);

	// Handling parameters creation/destruction dynamic access
	template<typename T> T* getPtr(const std::string& name){return (paramHash[name].getPtr<T>(constMemory.data()));}
	template<typename T> T& getRef(const std::string& name){return *(paramHash[name].getPtr<T>(constMemory.data()));}

	template<typename T>
	void addParam(const std::string& name, const T& defaultValue = T(), const std::string& desc = "")
	{
		if ( paramHash.count(name) > 0 )
			return;

		size_t offset = constMemory.size();
		size_t size = sizeof(T);

		constMemory.resize(offset + size);
		paramHash.emplace(name, Param(typeid(T).name(),offset,size,desc));

		getRef<T>(name) = defaultValue;
	}

	template<typename T>
	void addParamArray(const std::string& name, size_t number, const std::string& desc = "")
	{
		if ( paramHash.count(name) > 0 )
			return;

		size_t offset = constMemory.size();
		size_t size = number * sizeof(T);

		char type[256];
		snprintf(type, sizeof(type), "%s[%zu]", typeid(T).name(), number);

		constMemory.resize(offset + size);
		paramHash.emplace(name, Param(type,offset,size,desc));
	}

	void clearParams();

	// Render resources
	void createResources()
	{
		releaseResources();
		constBuffer = renderer->createConstantBuffer(constMemory.size());
	}

	void releaseResources()
	{
		if ( constBuffer && renderer != NULL )
			renderer->destroyBuffer(constBuffer);

		constBuffer = GpuBufferHandle();
	}

	void setShaderResources(){renderer->setPixelShaderConsts(constBuffer);}

	void updateParams()
	{
		// TODO: Use lazy resource creation for now, should probably figure out a better way post construction!
		if ( !constBuffer )
			createResources();

		renderer->updateShaderParams(constMemory.data(), constMemory.size(), constBuffer);
	}

	Renderer* renderer;
	GpuBufferHandle constBuffer;

	std::unordered_map<std::string,Param> paramHash;
	// Eigen::Vector4f is a 16-byte aligned SIMD type that is read and written in
	// place, so the storage must be 16-byte aligned (every parameter is a float4,
	// which keeps the offsets aligned as well).
	std::vector<byte, Eigen::aligned_allocator<byte>> constMemory;
};


class DefaultParams: public MaterialParameters
{
public:
	DefaultParams(Renderer* rendererIn);

private:
	DefaultParams(): MaterialParameters(NULL) {};
};

class PolygonParams: public MaterialParameters
{
public:
	PolygonParams(Renderer* rendererIn);

	void setColorModifier(Vec<float> colorMod, float alphaMod);
private:
	PolygonParams() : MaterialParameters(NULL){};
};


// Intermediate parameter class for any volume renderer,
// Handles channel colors and transfer functions.
class VolumeParams : public MaterialParameters
{
public:
	void setTransferFunction(int channel, Vec<float> transferFunction);
	void setRange(int channel, Vec<float> ranges);

	void setColor(int channel, Vec<float> color, float alphaMod);

protected:
	VolumeParams(Renderer* rendererIn);
	VolumeParams(Renderer* rendererIn, int numChannelsIn);

	//NOTE: This will reset all transfer function data
	void resetChannels(int numChannelsIn);
	void setDefaultParams();

private:
	static const Vec<float> defaultColors[6];

	// Invalid constructor
	VolumeParams() : MaterialParameters(NULL){}

	int numChannels;
};


class StaticVolumeParams : public VolumeParams
{
public:
	StaticVolumeParams(Renderer* rendererIn);
	StaticVolumeParams(Renderer* rendererIn, int numChannelsIn);

	void setGradientSampleDir(Vec<float> xDir, Vec<float> yDir, Vec<float> zDir);

private:
	StaticVolumeParams() : VolumeParams(NULL,0){};
};
