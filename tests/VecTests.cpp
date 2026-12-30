////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#include "TestFramework.h"

#include "Global/Vec.h"

#include <type_traits>

namespace
{
	const double tol = 1e-6;

	template <typename T>
	void checkVecNear(const Vec<T>& actual, double x, double y, double z, double tolerance = tol)
	{
		CHECK_NEAR(actual.x, x, tolerance);
		CHECK_NEAR(actual.y, y, tolerance);
		CHECK_NEAR(actual.z, z, tolerance);
	}
}

TEST_CASE(Vec, ConstructionAndIndexing)
{
	const Vec<float> zero;
	CHECK(zero == Vec<float>(0.0f, 0.0f, 0.0f));

	const Vec<int> splat(7);
	CHECK(splat == Vec<int>(7, 7, 7));

	Vec<float> v(1.0f, 2.0f, 3.0f);
	CHECK_EQ(v[0], 1.0f);
	CHECK_EQ(v[1], 2.0f);
	CHECK_EQ(v[2], 3.0f);
	CHECK_EQ(v.e[2], v.z);

	v[1] = 5.0f;
	CHECK_EQ(v.y, 5.0f);

	bool threw = false;
	try { v[3] = 0.0f; }
	catch ( const std::out_of_range& ) { threw = true; }
	CHECK(threw);

	// Converting copy truncates like static_cast
	const Vec<int> truncated(Vec<float>(1.9f, -2.9f, 3.1f));
	CHECK(truncated == Vec<int>(1, -2, 3));
}

TEST_CASE(Vec, VectorArithmetic)
{
	const Vec<float> a(1.0f, 2.0f, 3.0f);
	const Vec<float> b(4.0f, -5.0f, 0.5f);

	CHECK((a + b) == Vec<float>(5.0f, -3.0f, 3.5f));
	CHECK((a - b) == Vec<float>(-3.0f, 7.0f, 2.5f));
	CHECK((a * b) == Vec<float>(4.0f, -10.0f, 1.5f));
	CHECK((a / b) == Vec<float>(0.25f, -0.4f, 6.0f));
	CHECK((-a) == Vec<float>(-1.0f, -2.0f, -3.0f));

	// Subtraction is not commutative: guards against swapped operands
	CHECK((b - a) == Vec<float>(3.0f, -7.0f, -2.5f));

	Vec<float> accum(1.0f, 1.0f, 1.0f);
	accum += a;
	accum += 0.5f;
	CHECK(accum == Vec<float>(2.5f, 3.5f, 4.5f));
}

TEST_CASE(Vec, ScalarArithmetic)
{
	const Vec<float> a(2.0f, -4.0f, 8.0f);

	CHECK((a + 1.0f) == Vec<float>(3.0f, -3.0f, 9.0f));
	CHECK((a - 1.0f) == Vec<float>(1.0f, -5.0f, 7.0f));
	CHECK((a * 0.5f) == Vec<float>(1.0f, -2.0f, 4.0f));
	CHECK((a / 2.0f) == Vec<float>(1.0f, -2.0f, 4.0f));

	// Scalar on the left-hand side
	CHECK((0.5f * a) == Vec<float>(1.0f, -2.0f, 4.0f));
	CHECK((1.0f + a) == Vec<float>(3.0f, -3.0f, 9.0f));

	// Integer vectors keep integer semantics
	CHECK((Vec<int>(7, 8, -9) / 2) == Vec<int>(3, 4, -4));
}

TEST_CASE(Vec, MixedTypesPromoteToCommonType)
{
	static_assert(std::is_same<decltype(Vec<int>() + Vec<float>()), Vec<float>>::value, "int + float -> float");
	static_assert(std::is_same<decltype(Vec<float>() * 2.0), Vec<double>>::value, "float * double -> double");
	static_assert(std::is_same<decltype(Vec<float>::dot(Vec<float>(), Vec<double>())), double>::value, "dot -> double");

	const Vec<int> i(1, 2, 3);
	const Vec<float> f(0.5f, 0.25f, -1.5f);
	CHECK((i + f) == Vec<float>(1.5f, 2.25f, 1.5f));
	CHECK((i * 0.5) == Vec<double>(0.5, 1.0, 1.5));
}

TEST_CASE(Vec, DotProduct)
{
	const Vec<float> a(1.0f, 2.0f, 3.0f);
	const Vec<float> b(4.0f, 5.0f, 6.0f);

	CHECK_EQ(Vec<float>::dot(a, b), 32.0f);
	CHECK_EQ(Vec<float>::dot(b, a), 32.0f);
	CHECK_EQ(Vec<float>::dot(a, a), 14.0f);

	// Orthogonal axes
	CHECK_EQ(Vec<float>::dot(Vec<float>(1.0f, 0.0f, 0.0f), Vec<float>(0.0f, 1.0f, 0.0f)), 0.0f);
	CHECK_EQ(Vec<float>::dot(a, -a), -14.0f);
}

TEST_CASE(Vec, CrossProduct)
{
	const Vec<float> xAxis(1.0f, 0.0f, 0.0f);
	const Vec<float> yAxis(0.0f, 1.0f, 0.0f);
	const Vec<float> zAxis(0.0f, 0.0f, 1.0f);

	// Right-handed basis
	CHECK(Vec<float>::cross(xAxis, yAxis) == zAxis);
	CHECK(Vec<float>::cross(yAxis, zAxis) == xAxis);
	CHECK(Vec<float>::cross(zAxis, xAxis) == yAxis);

	// Anti-commutative
	CHECK(Vec<float>::cross(yAxis, xAxis) == -zAxis);

	const Vec<float> a(1.0f, 2.0f, 3.0f);
	const Vec<float> b(4.0f, 5.0f, 6.0f);
	const Vec<float> c = Vec<float>::cross(a, b);
	CHECK(c == Vec<float>(-3.0f, 6.0f, -3.0f));

	// Result is perpendicular to both inputs; parallel vectors give zero
	CHECK_EQ(Vec<float>::dot(c, a), 0.0f);
	CHECK_EQ(Vec<float>::dot(c, b), 0.0f);
	CHECK(Vec<float>::cross(a, a * 2.0f) == Vec<float>(0.0f, 0.0f, 0.0f));
}

TEST_CASE(Vec, ProductAndSum)
{
	CHECK_EQ(Vec<int>(2, 3, 4).product(), 24);
	CHECK_EQ(Vec<int>(2, 3, 4).sum(), 9);
	CHECK_EQ(Vec<int>(2, 0, 4).product(), 0);
	CHECK_EQ(Vec<float>(-1.5f, 2.0f, 4.0f).product(), -12.0f);

	// Volume dimensions overflow 32 bits but not size_t
	const Vec<size_t> dims(2048, 2048, 2048);
	CHECK_EQ(dims.product(), size_t(8589934592ull));
}

TEST_CASE(Vec, MaxAndMinValue)
{
	// Largest element in each position
	CHECK_EQ(Vec<int>(9, 2, 3).maxValue(), 9);
	CHECK_EQ(Vec<int>(1, 9, 3).maxValue(), 9);
	CHECK_EQ(Vec<int>(1, 2, 9).maxValue(), 9);

	CHECK_EQ(Vec<int>(-9, -2, -3).maxValue(), -2);
	CHECK_EQ(Vec<int>(5, 5, 5).maxValue(), 5);
	CHECK_EQ(Vec<float>(0.5f, -7.0f, 0.25f).maxValue(), 0.5f);

	CHECK_EQ(Vec<int>(9, 2, 3).minValue(), 2);
	CHECK_EQ(Vec<int>(-9, -2, -3).minValue(), -9);
}

TEST_CASE(Vec, LengthAndNormal)
{
	Vec<float> v(3.0f, 0.0f, -4.0f);
	CHECK_NEAR(v.lengthSqr(), 25.0, tol);
	CHECK_NEAR(v.length(), 5.0, tol);

	Vec<double> n = v.normal();
	checkVecNear(n, 0.6, 0.0, -0.8);
	CHECK_NEAR(n.length(), 1.0, tol);

	// Normalizing preserves direction for an arbitrary vector
	Vec<float> w(1.0f, -2.0f, 2.5f);
	Vec<double> wn = w.normal();
	CHECK_NEAR(wn.length(), 1.0, tol);
	CHECK_NEAR(Vec<double>::dot(wn, Vec<double>(w)), w.length(), tol);

	// An already-unit vector is unchanged
	Vec<float> unit(0.0f, 1.0f, 0.0f);
	checkVecNear(unit.normal(), 0.0, 1.0, 0.0);
}
