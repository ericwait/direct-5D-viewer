////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#include "TestFramework.h"

#include "D3d/MeshPrimitive.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <new>
#include <vector>

namespace
{
	const double tol = 1e-5;
	const float noHitDepth = (std::numeric_limits<float>::max)();	// parenthesized: Windows.h defines a max macro

	// Exposes the CPU-side geometry API. Built through the protected default
	// constructor, so no Renderer, shader, or GPU buffer is ever created.
	class TestMesh : public MeshPrimitive
	{
	public:
		TestMesh() = default;

		TestMesh(const std::vector<Vec<uint32_t>>& facesIn, const std::vector<Vec<float>>& verticesIn)
		{
			setupMesh(facesIn, verticesIn);
		}

		using MeshPrimitive::setupMesh;
		using MeshPrimitive::updateCenterOfMass;
		using MeshPrimitive::getCenterOfMass;
		using MeshPrimitive::intersectTriangle;

		// Changes geometry without the recompute that setupMesh() performs
		void setVerticesOnly(const std::vector<Vec<float>>& verticesIn) { vertices = verticesIn; }

		Renderer* getRenderer() const { return renderer; }
		size_t getNumFaces() const { return numFaces; }
		size_t getNumVerts() const { return numVerts; }
		int getVertShaderIdx() const { return vertShaderIdx; }
		VertexLayout::Types getLayoutType() { return layout.getType(); }
		ID3D11Buffer* getVertexBuffer() const { return vertexBuffer; }
		ID3D11Buffer* getIndexBuffer() const { return indexBuffer; }
		size_t getFaceCount() const { return faces.size(); }
		size_t getVertexCount() const { return vertices.size(); }
	};

	// Triangle in the z = 0 plane, counter-clockwise when viewed from +Z
	const std::vector<Vec<float>> triVerts = {
		Vec<float>(0.0f, 0.0f, 0.0f),
		Vec<float>(1.0f, 0.0f, 0.0f),
		Vec<float>(0.0f, 1.0f, 0.0f)};
	const std::vector<Vec<uint32_t>> triFaces = {Vec<uint32_t>(0, 1, 2)};

	void checkVecNear(const Vec<float>& actual, float x, float y, float z)
	{
		CHECK_NEAR(actual.x, x, tol);
		CHECK_NEAR(actual.y, y, tol);
		CHECK_NEAR(actual.z, z, tol);
	}
}

// Regression: the default constructor used to leave renderer, counts, and the
// D3D buffer pointers uninitialized, so the destructor released garbage.
TEST_CASE(MeshPrimitive, DefaultConstructorInitializesEveryMember)
{
	// Construct over poisoned storage so any member left uninitialized is visibly garbage
	alignas(TestMesh) unsigned char storage[sizeof(TestMesh)];
	std::memset(storage, 0xCD, sizeof(storage));

	TestMesh* mesh = new (storage) TestMesh();

	CHECK(mesh->getRenderer() == nullptr);
	CHECK_EQ(mesh->getNumFaces(), size_t(0));
	CHECK_EQ(mesh->getNumVerts(), size_t(0));
	CHECK_EQ(mesh->getVertShaderIdx(), -1);
	CHECK(mesh->getLayoutType() == VertexLayout::Types::P);
	CHECK(mesh->getVertexBuffer() == nullptr);
	CHECK(mesh->getIndexBuffer() == nullptr);
	CHECK_EQ(mesh->getFaceCount(), size_t(0));
	CHECK_EQ(mesh->getVertexCount(), size_t(0));
	checkVecNear(mesh->getCenterOfMass(), 0.0f, 0.0f, 0.0f);

	// Must not Release() anything: there are no GPU resources
	mesh->~TestMesh();
}

TEST_CASE(MeshPrimitive, SetupMeshComputesCenterOfMass)
{
	TestMesh mesh;
	mesh.setupMesh(triFaces, triVerts);

	CHECK_EQ(mesh.getFaceCount(), size_t(1));
	CHECK_EQ(mesh.getVertexCount(), size_t(3));
	checkVecNear(mesh.getCenterOfMass(), 1.0f / 3.0f, 1.0f / 3.0f, 0.0f);

	// Asymmetric box corners so every axis has a distinct mean
	const std::vector<Vec<float>> boxVerts = {
		Vec<float>(-1.0f, 2.0f, 10.0f), Vec<float>(3.0f, 2.0f, 10.0f),
		Vec<float>(-1.0f, 6.0f, 10.0f), Vec<float>(3.0f, 6.0f, 10.0f),
		Vec<float>(-1.0f, 2.0f, -4.0f), Vec<float>(3.0f, 2.0f, -4.0f),
		Vec<float>(-1.0f, 6.0f, -4.0f), Vec<float>(3.0f, 6.0f, -4.0f)};

	mesh.setupMesh(std::vector<Vec<uint32_t>>(), boxVerts);
	checkVecNear(mesh.getCenterOfMass(), 1.0f, 4.0f, 3.0f);
}

TEST_CASE(MeshPrimitive, UpdateCenterOfMassTracksVertexChanges)
{
	TestMesh mesh(triFaces, triVerts);

	// Stale until explicitly recomputed
	mesh.setVerticesOnly({Vec<float>(2.0f, 4.0f, 6.0f), Vec<float>(4.0f, 8.0f, -6.0f)});
	checkVecNear(mesh.getCenterOfMass(), 1.0f / 3.0f, 1.0f / 3.0f, 0.0f);

	mesh.updateCenterOfMass();
	checkVecNear(mesh.getCenterOfMass(), 3.0f, 6.0f, 0.0f);

	// Recomputing is idempotent (the sum does not accumulate across calls)
	mesh.updateCenterOfMass();
	checkVecNear(mesh.getCenterOfMass(), 3.0f, 6.0f, 0.0f);

	mesh.setVerticesOnly({Vec<float>(-7.0f, 0.5f, 2.0f)});
	mesh.updateCenterOfMass();
	checkVecNear(mesh.getCenterOfMass(), -7.0f, 0.5f, 2.0f);
}

// Regression: an empty mesh used to divide by zero and produce a NaN center.
TEST_CASE(MeshPrimitive, EmptyMeshHasZeroCenterOfMass)
{
	TestMesh mesh;

	mesh.updateCenterOfMass();
	Vec<float> center = mesh.getCenterOfMass();
	CHECK(std::isfinite(center.x) && std::isfinite(center.y) && std::isfinite(center.z));
	checkVecNear(center, 0.0f, 0.0f, 0.0f);

	// Emptying a populated mesh resets the center instead of keeping the old one
	mesh.setupMesh(triFaces, triVerts);
	mesh.setupMesh(std::vector<Vec<uint32_t>>(), std::vector<Vec<float>>());
	center = mesh.getCenterOfMass();
	CHECK(std::isfinite(center.x) && std::isfinite(center.y) && std::isfinite(center.z));
	checkVecNear(center, 0.0f, 0.0f, 0.0f);

	// Nothing to hit
	float depth = 0.0f;
	CHECK(!mesh.checkIntersect(Vec<float>(0.0f, 0.0f, 1.0f), Vec<float>(0.0f, 0.0f, -1.0f), depth));
	CHECK_EQ(depth, noHitDepth);
}

TEST_CASE(MeshPrimitive, FrontFacingTriangleHit)
{
	TestMesh mesh(triFaces, triVerts);

	// From +Z looking down onto the counter-clockwise face
	const Vec<float> rayOrigin(0.2f, 0.3f, 2.0f);
	const Vec<float> rayDir(0.0f, 0.0f, -1.0f);

	Vec<float> triCoord;
	REQUIRE(mesh.intersectTriangle(triFaces[0], rayOrigin, rayDir, triCoord));

	// (u, v) are the barycentric weights of vertices 1 and 2; z is the ray parameter t
	checkVecNear(triCoord, 0.2f, 0.3f, 2.0f);

	float depth = 0.0f;
	CHECK(mesh.checkIntersect(rayOrigin, rayDir, depth));
	CHECK_NEAR(depth, 2.0, tol);
}

// Regression: for a back-facing triangle (negative determinant) tvec was
// computed with the wrong operands instead of vertices[face.x] - lclPntVec,
// so hits from behind were missed or returned wrong coordinates.
TEST_CASE(MeshPrimitive, BackFacingTriangleHit)
{
	TestMesh mesh(triFaces, triVerts);

	// From -Z looking up: the same triangle now winds clockwise
	const Vec<float> rayOrigin(0.2f, 0.3f, -2.0f);
	const Vec<float> rayDir(0.0f, 0.0f, 1.0f);

	Vec<float> triCoord;
	REQUIRE(mesh.intersectTriangle(triFaces[0], rayOrigin, rayDir, triCoord));

	// Identical hit point and distance as the front-facing case
	checkVecNear(triCoord, 0.2f, 0.3f, 2.0f);

	float depth = 0.0f;
	CHECK(mesh.checkIntersect(rayOrigin, rayDir, depth));
	CHECK_NEAR(depth, 2.0, tol);

	// The reported coordinates reconstruct the actual hit point on both sides
	const Vec<float> hit = triVerts[0] * (1.0f - triCoord.x - triCoord.y) + triVerts[1] * triCoord.x + triVerts[2] * triCoord.y;
	checkVecNear(hit, 0.2f, 0.3f, 0.0f);
	checkVecNear(rayOrigin + rayDir * triCoord.z, 0.2f, 0.3f, 0.0f);
}

TEST_CASE(MeshPrimitive, BackFacingHitOnObliqueTriangle)
{
	// A tilted triangle away from the origin, hit by a non-axis-aligned ray from
	// each side: exercises every term of the back-face branch.
	const std::vector<Vec<float>> verts = {
		Vec<float>(1.0f, 1.0f, 1.0f),
		Vec<float>(4.0f, 1.5f, 2.0f),
		Vec<float>(1.5f, 5.0f, 3.0f)};
	const Vec<uint32_t> face(0, 1, 2);
	TestMesh mesh({face}, verts);

	const float u = 0.25f;
	const float v = 0.5f;
	const Vec<float> target = verts[0] * (1.0f - u - v) + verts[1] * u + verts[2] * v;

	const Vec<float> frontOrigin(2.0f, 2.0f, 9.0f);
	const Vec<float> backOrigin(3.0f, 1.0f, -6.0f);

	for ( const Vec<float>& rayOrigin : {frontOrigin, backOrigin} )
	{
		// Unnormalized direction that reaches the target at exactly t = 1
		const Vec<float> rayDir = target - rayOrigin;

		Vec<float> triCoord;
		REQUIRE(mesh.intersectTriangle(face, rayOrigin, rayDir, triCoord));
		checkVecNear(triCoord, u, v, 1.0f);

		float depth = 0.0f;
		CHECK(mesh.checkIntersect(rayOrigin, rayDir, depth));
		CHECK_NEAR(depth, 1.0, tol);
	}

	// The two origins really are on opposite sides of the triangle
	const Vec<float> normal = Vec<float>::cross(verts[1] - verts[0], verts[2] - verts[0]);
	CHECK(Vec<float>::dot(normal, frontOrigin - verts[0]) * Vec<float>::dot(normal, backOrigin - verts[0]) < 0.0f);
}

TEST_CASE(MeshPrimitive, RayMissesTriangle)
{
	TestMesh mesh(triFaces, triVerts);
	const Vec<float> down(0.0f, 0.0f, -1.0f);
	const Vec<float> up(0.0f, 0.0f, 1.0f);

	// Crosses the triangle's plane outside each edge (u < 0, v < 0, u + v > 1), from both sides
	const Vec<float> outside[] = {
		Vec<float>(-0.1f, 0.5f, 0.0f),
		Vec<float>(0.5f, -0.1f, 0.0f),
		Vec<float>(0.6f, 0.6f, 0.0f),
		Vec<float>(2.0f, 2.0f, 0.0f)};

	for ( const Vec<float>& point : outside )
	{
		Vec<float> triCoord;
		float depth = 0.0f;

		CHECK(!mesh.intersectTriangle(triFaces[0], point + Vec<float>(0.0f, 0.0f, 1.0f), down, triCoord));
		CHECK(!mesh.checkIntersect(point + Vec<float>(0.0f, 0.0f, 1.0f), down, depth));
		CHECK_EQ(depth, noHitDepth);

		CHECK(!mesh.intersectTriangle(triFaces[0], point - Vec<float>(0.0f, 0.0f, 1.0f), up, triCoord));
		CHECK(!mesh.checkIntersect(point - Vec<float>(0.0f, 0.0f, 1.0f), up, depth));
		CHECK_EQ(depth, noHitDepth);
	}
}

TEST_CASE(MeshPrimitive, ParallelRayDoesNotIntersect)
{
	TestMesh mesh(triFaces, triVerts);

	Vec<float> triCoord;
	float depth = 0.0f;

	// Parallel to the triangle's plane, passing above it
	const Vec<float> aboveOrigin(-1.0f, 0.25f, 1.0f);
	const Vec<float> alongX(1.0f, 0.0f, 0.0f);
	CHECK(!mesh.intersectTriangle(triFaces[0], aboveOrigin, alongX, triCoord));
	CHECK(!mesh.checkIntersect(aboveOrigin, alongX, depth));
	CHECK_EQ(depth, noHitDepth);

	// Lying exactly in the plane (degenerate: determinant is zero)
	const Vec<float> inPlaneOrigin(-1.0f, 0.25f, 0.0f);
	CHECK(!mesh.intersectTriangle(triFaces[0], inPlaneOrigin, alongX, triCoord));
	CHECK(!mesh.checkIntersect(inPlaneOrigin, alongX, depth));
	CHECK_EQ(depth, noHitDepth);

	const Vec<float> diagonal(1.0f, -1.0f, 0.0f);
	CHECK(!mesh.checkIntersect(Vec<float>(0.0f, 2.0f, 3.0f), diagonal, depth));
	CHECK_EQ(depth, noHitDepth);
}

TEST_CASE(MeshPrimitive, TriangleBehindRayOriginIsRejected)
{
	TestMesh mesh(triFaces, triVerts);

	// The ray's supporting line crosses the triangle, but behind the origin (t < 0)
	const Vec<float> origins[] = {Vec<float>(0.2f, 0.3f, 2.0f), Vec<float>(0.2f, 0.3f, -2.0f)};
	const Vec<float> awayDirs[] = {Vec<float>(0.0f, 0.0f, 1.0f), Vec<float>(0.0f, 0.0f, -1.0f)};

	for ( int i = 0; i < 2; ++i )
	{
		// The line test reports the crossing with a negative ray parameter...
		Vec<float> triCoord;
		REQUIRE(mesh.intersectTriangle(triFaces[0], origins[i], awayDirs[i], triCoord));
		CHECK_NEAR(triCoord.z, -2.0, tol);

		// ...which checkIntersect must not treat as a pick
		float depth = 0.0f;
		CHECK(!mesh.checkIntersect(origins[i], awayDirs[i], depth));
		CHECK_EQ(depth, noHitDepth);
	}
}

TEST_CASE(MeshPrimitive, CheckIntersectReturnsNearestFace)
{
	// Three stacked copies of the triangle at z = 0, -3, and +5. The face list is
	// deliberately not in depth order, and the middle one winds the other way.
	std::vector<Vec<float>> verts;
	for ( float z : {-3.0f, 0.0f, 5.0f} )
	{
		for ( const Vec<float>& v : triVerts )
			verts.push_back(Vec<float>(v.x, v.y, z));
	}

	const std::vector<Vec<uint32_t>> faces = {
		Vec<uint32_t>(0, 1, 2),		// z = -3
		Vec<uint32_t>(3, 5, 4),		// z = 0, reversed winding
		Vec<uint32_t>(6, 7, 8)};	// z = +5

	TestMesh mesh(faces, verts);
	float depth = 0.0f;

	// From above everything: z = +5 is nearest
	CHECK(mesh.checkIntersect(Vec<float>(0.25f, 0.25f, 10.0f), Vec<float>(0.0f, 0.0f, -1.0f), depth));
	CHECK_NEAR(depth, 5.0, tol);

	// From between z = 0 and z = +5 looking down: the face behind is ignored,
	// the reversed-winding face at z = 0 is nearest
	CHECK(mesh.checkIntersect(Vec<float>(0.25f, 0.25f, 2.0f), Vec<float>(0.0f, 0.0f, -1.0f), depth));
	CHECK_NEAR(depth, 2.0, tol);

	// From below everything looking up: z = -3 is nearest
	CHECK(mesh.checkIntersect(Vec<float>(0.25f, 0.25f, -4.0f), Vec<float>(0.0f, 0.0f, 1.0f), depth));
	CHECK_NEAR(depth, 1.0, tol);

	// From above everything looking up: all faces are behind
	CHECK(!mesh.checkIntersect(Vec<float>(0.25f, 0.25f, 10.0f), Vec<float>(0.0f, 0.0f, 1.0f), depth));
	CHECK_EQ(depth, noHitDepth);
}

TEST_CASE(MeshPrimitive, UnitQuadIsPickableAcrossBothTriangles)
{
	// The shared unit quad used by widgets and text: two triangles covering [-0.5, 0.5]^2
	const std::vector<Vec<uint32_t>> faces(MeshPrimitive::unitQuadIdx, MeshPrimitive::unitQuadIdx + 2);
	const std::vector<Vec<float>> verts(MeshPrimitive::unitQuadVerts, MeshPrimitive::unitQuadVerts + 4);
	TestMesh mesh(faces, verts);

	checkVecNear(mesh.getCenterOfMass(), 0.0f, 0.0f, 0.0f);

	const Vec<float> dir(0.0f, 0.0f, 1.0f);
	float depth = 0.0f;

	// One sample inside each triangle, on either side of the shared diagonal
	CHECK(mesh.checkIntersect(Vec<float>(-0.4f, -0.3f, -1.0f), dir, depth));
	CHECK_NEAR(depth, 1.0, tol);
	CHECK(mesh.checkIntersect(Vec<float>(0.4f, 0.3f, -1.0f), dir, depth));
	CHECK_NEAR(depth, 1.0, tol);

	// Just outside the quad
	CHECK(!mesh.checkIntersect(Vec<float>(0.6f, 0.0f, -1.0f), dir, depth));
	CHECK(!mesh.checkIntersect(Vec<float>(0.0f, -0.6f, -1.0f), dir, depth));
}
