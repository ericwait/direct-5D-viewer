#pragma once

#include "D3d/Renderer.h"
#include "Rhi/GpuTypes.h"
#include "stb_truetype.h"

#include <string>
#include <vector>

class Texture
{
public:
	virtual GpuSamplerHandle getSampler() = 0;
	virtual GpuTextureHandle getTexture() = 0;

	virtual ~Texture(){}

protected:
	Texture(){}

private:
	Texture(const Texture& other){}
};


class ConstTextureBase : public Texture
{
protected:
	ConstTextureBase(Renderer* rendererIn);

	virtual GpuSamplerHandle getSampler() { return sampler; }
	virtual GpuTextureHandle getTexture() { return texture; }
	virtual ~ConstTextureBase();

private:
	ConstTextureBase(){}

protected:
	Renderer* renderer;

	GpuTextureHandle texture;
	GpuSamplerHandle sampler;
};


class Const3DTexture : public ConstTextureBase
{
public:
	Const3DTexture(Renderer* rendererIn, Vec<size_t> dims, const unsigned char* texData);

private:
	Const3DTexture();
	
	Vec<size_t> dims;
};


class TextRenderer;

class TextAtlasTexture : public ConstTextureBase
{
	friend class TextRenderer;
public:
	TextAtlasTexture(Renderer* rendererIn, const std::string& fontFace, int textHeightPx, int charStart, int charCount);

	bool getWhitespaceOffset(int c, float lineStart, Vec<float>& cursor);
	bool getCharQuad(int c, Vec<float>& cursor, Vec<float> quadPos[4], Vec<float> quadUVs[4]);

private:
	bool computeAtlasSize(int numChars, Vec<int> charBox);
	// Bakes the atlas from a TrueType font file, or from the built-in bitmap
	// font when that file cannot be used. Returns the number of baked characters.
	size_t bakeTextAtlas(const std::string& fontFace, int textHeightPx, int charStart, int charCount);
	bool bakeTrueTypeAtlas(const std::string& fontFace, int textHeightPx, int charStart, int charCount);
	bool bakeBuiltinAtlas(int textHeightPx, int charStart, int charCount);

	// Total texture dimensions in pixels
	Vec<size_t> atlasDims;
	std::vector<uint8_t> atlas;

	int atlasStart;
	Vec<int> maxCharBox;
	Vec<float> wsOffset;
	std::vector<stbtt_bakedchar> charInfo;
};
