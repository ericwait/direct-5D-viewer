////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#include "TestFramework.h"

#include "D3d/VertexLayouts.h"
#include "Global/Color.h"

#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace
{
	const size_t floatSize = sizeof(float);
	const uint8_t fillByte = 0xAB;

	// allocLayout() hands back a raw new uint8_t[]; own it so no test can leak it
	using VertexBuffer = std::unique_ptr<uint8_t[]>;

	VertexBuffer allocFilled(VertexLayout& layout, size_t numVerts)
	{
		VertexBuffer buffer(static_cast<uint8_t*>(layout.allocLayout(numVerts)));
		std::memset(buffer.get(), fillByte, numVerts * layout.getVertSize());
		return buffer;
	}

	float floatAt(const VertexBuffer& buffer, size_t byteOffset)
	{
		float value;
		std::memcpy(&value, buffer.get() + byteOffset, sizeof(value));
		return value;
	}

	bool isUntouched(const VertexBuffer& buffer, size_t byteOffset, size_t numBytes)
	{
		for ( size_t i = 0; i < numBytes; ++i )
		{
			if ( buffer[byteOffset + i] != fillByte )
				return false;
		}

		return true;
	}
}

TEST_CASE(VertexLayout, VertSizeMatchesAttributeSizes)
{
	// Position/Normal/TextureUV are 3 floats, Color/ColorBack are 4 floats
	CHECK_EQ(VertexLayout(VertexLayout::Types::P).getVertSize(), 3 * floatSize);
	CHECK_EQ(VertexLayout(VertexLayout::Types::PNC).getVertSize(), (3 + 3 + 4) * floatSize);
	CHECK_EQ(VertexLayout(VertexLayout::Types::PTCC).getVertSize(), (3 + 3 + 4 + 4) * floatSize);

	CHECK_EQ(VertexLayout(VertexLayout::Types::P).getVertSize(), size_t(12));
	CHECK_EQ(VertexLayout(VertexLayout::Types::PNC).getVertSize(), size_t(40));
	CHECK_EQ(VertexLayout(VertexLayout::Types::PTCC).getVertSize(), size_t(56));

	// Remaining layouts, plus the default
	CHECK_EQ(VertexLayout(VertexLayout::Types::PN).getVertSize(), size_t(24));
	CHECK_EQ(VertexLayout(VertexLayout::Types::PT).getVertSize(), size_t(24));
	CHECK_EQ(VertexLayout(VertexLayout::Types::PNT).getVertSize(), size_t(36));
	CHECK_EQ(VertexLayout(VertexLayout::Types::PTC).getVertSize(), size_t(40));
	CHECK_EQ(VertexLayout(VertexLayout::Types::PNTC).getVertSize(), size_t(52));
	CHECK_EQ(VertexLayout(VertexLayout::Types::PNTCC).getVertSize(), size_t(68));

	VertexLayout defaultLayout;
	CHECK(defaultLayout.getType() == VertexLayout::Types::P);
	CHECK_EQ(defaultLayout.getVertSize(), size_t(12));
}

TEST_CASE(VertexLayout, ValidAttributeReflectsLayoutType)
{
	VertexLayout p(VertexLayout::Types::P);
	CHECK(p.validAttribute(VertexLayout::Attributes::Position));
	CHECK(!p.validAttribute(VertexLayout::Attributes::Normal));
	CHECK(!p.validAttribute(VertexLayout::Attributes::TextureUV));
	CHECK(!p.validAttribute(VertexLayout::Attributes::Color));
	CHECK(!p.validAttribute(VertexLayout::Attributes::ColorBack));

	VertexLayout pnc(VertexLayout::Types::PNC);
	CHECK(pnc.validAttribute(VertexLayout::Attributes::Position));
	CHECK(pnc.validAttribute(VertexLayout::Attributes::Normal));
	CHECK(!pnc.validAttribute(VertexLayout::Attributes::TextureUV));
	CHECK(pnc.validAttribute(VertexLayout::Attributes::Color));
	CHECK(!pnc.validAttribute(VertexLayout::Attributes::ColorBack));

	VertexLayout ptcc(VertexLayout::Types::PTCC);
	CHECK(ptcc.validAttribute(VertexLayout::Attributes::Position));
	CHECK(!ptcc.validAttribute(VertexLayout::Attributes::Normal));
	CHECK(ptcc.validAttribute(VertexLayout::Attributes::TextureUV));
	CHECK(ptcc.validAttribute(VertexLayout::Attributes::Color));
	CHECK(ptcc.validAttribute(VertexLayout::Attributes::ColorBack));
}

TEST_CASE(VertexLayout, NameAndInputDescriptionMatchLayout)
{
	VertexLayout ptcc(VertexLayout::Types::PTCC);
	CHECK_EQ(ptcc.getName(), std::string("PTCC"));

	const std::vector<GpuVertexAttribute>& desc = ptcc.getLayoutDesc();
	REQUIRE(desc.size() == 4);

	const char* expectedSemantic[] = {"POSITION", "TEXCOORD", "COLOR", "COLOR"};
	const uint32_t expectedSemanticIdx[] = {0, 0, 0, 1};
	const uint32_t expectedFloatCount[] = {3, 3, 4, 4};
	const uint32_t expectedOffset[] = {0, 12, 24, 40};

	for ( size_t i = 0; i < desc.size(); ++i )
	{
		REQUIRE(desc[i].semantic != nullptr);
		CHECK_EQ(std::string(desc[i].semantic), std::string(expectedSemantic[i]));
		CHECK_EQ(desc[i].semanticIndex, expectedSemanticIdx[i]);
		CHECK_EQ(desc[i].floatCount, expectedFloatCount[i]);
		CHECK_EQ(desc[i].byteOffset, expectedOffset[i]);
	}

	// The description is shared by every layout of the same type
	CHECK(&VertexLayout(VertexLayout::Types::PTCC).getLayoutDesc() == &desc);
}

TEST_CASE(VertexLayout, InputDescriptionsCoverEveryLayoutWithoutGaps)
{
	const VertexLayout::Types allTypes[] = {
		VertexLayout::Types::P, VertexLayout::Types::PN, VertexLayout::Types::PT, VertexLayout::Types::PNT,
		VertexLayout::Types::PNC, VertexLayout::Types::PTC, VertexLayout::Types::PTCC, VertexLayout::Types::PNTC,
		VertexLayout::Types::PNTCC};

	for ( VertexLayout::Types type : allTypes )
	{
		VertexLayout layout(type);
		const std::vector<GpuVertexAttribute>& desc = layout.getLayoutDesc();

		// One entry per attribute named by the layout, e.g. "PNC" has three
		CHECK_EQ(desc.size(), layout.getName().size());
		REQUIRE(!desc.empty());
		CHECK_EQ(std::string(desc[0].semantic), std::string("POSITION"));

		// Attributes are packed back to back and add up to the vertex size
		uint32_t expectedOffset = 0;
		for ( const GpuVertexAttribute& attr : desc )
		{
			CHECK_EQ(attr.byteOffset, expectedOffset);
			CHECK(attr.floatCount == 3 || attr.floatCount == 4);
			expectedOffset += attr.floatCount * uint32_t(sizeof(float));
		}

		CHECK_EQ(size_t(expectedOffset), layout.getVertSize());
	}

	// A back color is the second COLOR semantic
	const std::vector<GpuVertexAttribute>& pntcc = VertexLayout(VertexLayout::Types::PNTCC).getLayoutDesc();
	REQUIRE(pntcc.size() == 5);
	CHECK_EQ(std::string(pntcc[3].semantic), std::string("COLOR"));
	CHECK_EQ(pntcc[3].semanticIndex, uint32_t(0));
	CHECK_EQ(std::string(pntcc[4].semantic), std::string("COLOR"));
	CHECK_EQ(pntcc[4].semanticIndex, uint32_t(1));
}

TEST_CASE(VertexLayout, SliceIntoLayoutInterleavesPNC)
{
	VertexLayout layout(VertexLayout::Types::PNC);
	const size_t numVerts = 3;
	const size_t vertSize = layout.getVertSize();
	REQUIRE(vertSize == 40);

	const std::vector<Vec<float>> positions = {
		Vec<float>(1.0f, 2.0f, 3.0f), Vec<float>(4.0f, 5.0f, 6.0f), Vec<float>(7.0f, 8.0f, 9.0f)};
	const std::vector<Vec<float>> normals = {
		Vec<float>(0.1f, 0.2f, 0.3f), Vec<float>(0.4f, 0.5f, 0.6f), Vec<float>(0.7f, 0.8f, 0.9f)};
	const std::vector<Color> colors = {
		Color(10.0f, 11.0f, 12.0f, 13.0f), Color(20.0f, 21.0f, 22.0f, 23.0f), Color(30.0f, 31.0f, 32.0f, 33.0f)};

	// The slicing code treats these as tightly packed float arrays
	static_assert(sizeof(Vec<float>) == 3 * sizeof(float), "Vec<float> must be 3 packed floats");
	static_assert(sizeof(Color) == 4 * sizeof(float), "Color must be 4 packed floats");

	VertexBuffer buffer = allocFilled(layout, numVerts);

	// Position only: the normal and color slots of every vertex stay untouched
	layout.sliceIntoLayout(buffer.get(), VertexLayout::Attributes::Position, numVerts, positions[0].e);
	for ( size_t v = 0; v < numVerts; ++v )
		CHECK(isUntouched(buffer, v * vertSize + 12, vertSize - 12));

	layout.sliceIntoLayout(buffer.get(), VertexLayout::Attributes::Normal, numVerts, normals[0].e);
	layout.sliceIntoLayout(buffer.get(), VertexLayout::Attributes::Color, numVerts, colors[0].e);

	// Byte offsets within a vertex: position 0, normal 12, color 24
	for ( size_t v = 0; v < numVerts; ++v )
	{
		const size_t base = v * vertSize;
		for ( size_t i = 0; i < 3; ++i )
		{
			CHECK_EQ(floatAt(buffer, base + 0 + i * floatSize), positions[v].e[i]);
			CHECK_EQ(floatAt(buffer, base + 12 + i * floatSize), normals[v].e[i]);
		}

		for ( size_t i = 0; i < 4; ++i )
			CHECK_EQ(floatAt(buffer, base + 24 + i * floatSize), colors[v].e[i]);
	}

	// Spot-check absolute offsets so an off-by-one-vertex error cannot hide
	CHECK_EQ(floatAt(buffer, 0), 1.0f);
	CHECK_EQ(floatAt(buffer, 40), 4.0f);
	CHECK_EQ(floatAt(buffer, 80 + 12), 0.7f);
	CHECK_EQ(floatAt(buffer, 80 + 24 + 12), 33.0f);

	// No filler remains: every byte of a PNC vertex belongs to an attribute
	CHECK(std::memchr(buffer.get(), fillByte, numVerts * vertSize) == nullptr);
}

TEST_CASE(VertexLayout, SliceIntoLayoutPlacesPTCCAttributes)
{
	VertexLayout layout(VertexLayout::Types::PTCC);
	const size_t numVerts = 2;
	const size_t vertSize = layout.getVertSize();
	REQUIRE(vertSize == 56);

	const std::vector<Vec<float>> uvs = {Vec<float>(0.25f, 0.5f, 0.0f), Vec<float>(0.75f, 1.0f, 0.0f)};
	const std::vector<Color> backColors = {Color(1.0f, 2.0f, 3.0f, 4.0f), Color(5.0f, 6.0f, 7.0f, 8.0f)};

	VertexBuffer buffer = allocFilled(layout, numVerts);

	// Write only the attributes on either side of Color: byte offsets 12 and 40
	layout.sliceIntoLayout(buffer.get(), VertexLayout::Attributes::TextureUV, numVerts, uvs[0].e);
	layout.sliceIntoLayout(buffer.get(), VertexLayout::Attributes::ColorBack, numVerts, backColors[0].e);

	for ( size_t v = 0; v < numVerts; ++v )
	{
		const size_t base = v * vertSize;

		CHECK(isUntouched(buffer, base + 0, 12));		// Position
		CHECK(isUntouched(buffer, base + 24, 16));		// Color

		for ( size_t i = 0; i < 3; ++i )
			CHECK_EQ(floatAt(buffer, base + 12 + i * floatSize), uvs[v].e[i]);

		for ( size_t i = 0; i < 4; ++i )
			CHECK_EQ(floatAt(buffer, base + 40 + i * floatSize), backColors[v].e[i]);
	}
}

TEST_CASE(VertexLayout, SliceIntoLayoutHonorsNumVertsAndCustomPitch)
{
	VertexLayout layout(VertexLayout::Types::P);
	const std::vector<Vec<float>> positions = {
		Vec<float>(1.0f, 2.0f, 3.0f), Vec<float>(4.0f, 5.0f, 6.0f), Vec<float>(7.0f, 8.0f, 9.0f)};

	// Writing fewer vertices than allocated leaves the tail alone
	{
		VertexBuffer buffer = allocFilled(layout, 3);
		layout.sliceIntoLayout(buffer.get(), VertexLayout::Attributes::Position, 2, positions[0].e);

		CHECK_EQ(floatAt(buffer, 0), 1.0f);
		CHECK_EQ(floatAt(buffer, 12 + 8), 6.0f);
		CHECK(isUntouched(buffer, 24, 12));

		// Zero vertices is a no-op
		VertexBuffer untouched = allocFilled(layout, 3);
		layout.sliceIntoLayout(untouched.get(), VertexLayout::Attributes::Position, 0, positions[0].e);
		CHECK(isUntouched(untouched, 0, 36));
	}

	// An explicit output pitch strides over padding between vertices
	{
		const size_t pitch = 20;
		const size_t numVerts = 3;
		std::vector<uint8_t> raw(numVerts * pitch, fillByte);

		layout.sliceIntoLayout(raw.data(), VertexLayout::Attributes::Position, numVerts, positions[0].e, pitch);

		for ( size_t v = 0; v < numVerts; ++v )
		{
			float value[3];
			std::memcpy(value, raw.data() + v * pitch, sizeof(value));
			CHECK_EQ(value[0], positions[v].x);
			CHECK_EQ(value[1], positions[v].y);
			CHECK_EQ(value[2], positions[v].z);

			for ( size_t i = 12; i < pitch; ++i )
				CHECK_EQ(int(raw[v * pitch + i]), int(fillByte));
		}
	}
}
