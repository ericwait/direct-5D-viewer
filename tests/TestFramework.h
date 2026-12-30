////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

// Minimal, dependency-free unit test harness.
//
//   TEST_CASE(Suite, Name) { CHECK(1 + 1 == 2); }
//
// CHECK* records a failure and keeps going; REQUIRE records a failure and
// abandons the current test case. Failures may be reported from any thread.

#pragma once

#include <chrono>
#include <cmath>
#include <sstream>
#include <string>
#include <thread>

namespace testfw
{
	using TestFunc = void (*)();

	// Thrown by REQUIRE to abandon the current test case.
	struct AbortTest {};

	struct Registrar
	{
		Registrar(const char* suite, const char* name, TestFunc func);
	};

	// Thread-safe: records a failure against the currently running test case.
	void reportFailure(const char* file, int line, const std::string& message);

	// Runs every registered test whose "Suite.Name" contains filter (empty = all).
	// Returns the number of failed test cases.
	int runAll(const std::string& filter);

	template <typename A, typename B>
	void checkEqual(const A& actual, const B& expected, const char* actualExpr, const char* expectedExpr,
		const char* file, int line)
	{
		if ( actual == expected )
			return;

		std::ostringstream msg;
		msg << "CHECK_EQ(" << actualExpr << ", " << expectedExpr << "): got " << actual << ", expected " << expected;
		reportFailure(file, line, msg.str());
	}

	inline void checkNear(double actual, double expected, double tolerance, const char* actualExpr,
		const char* expectedExpr, const char* file, int line)
	{
		// Written so that a NaN on either side fails the check
		if ( std::abs(actual - expected) <= tolerance )
			return;

		std::ostringstream msg;
		msg << "CHECK_NEAR(" << actualExpr << ", " << expectedExpr << "): got " << actual << ", expected " << expected
			<< " +/- " << tolerance;
		reportFailure(file, line, msg.str());
	}

	// Polls predicate until it holds or the timeout expires; returns its final value.
	template <typename Predicate>
	bool waitUntil(Predicate predicate, std::chrono::milliseconds timeout = std::chrono::seconds(10))
	{
		const auto deadline = std::chrono::steady_clock::now() + timeout;
		while ( !predicate() )
		{
			if ( std::chrono::steady_clock::now() >= deadline )
				return predicate();

			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}

		return true;
	}
}

#define TEST_CASE(suite, name) \
	static void suite##_##name(); \
	static const testfw::Registrar suite##_##name##_registrar(#suite, #name, &suite##_##name); \
	static void suite##_##name()

#define CHECK(condition) \
	do { if ( !(condition) ) testfw::reportFailure(__FILE__, __LINE__, "CHECK(" #condition ")"); } while ( false )

#define REQUIRE(condition) \
	do { if ( !(condition) ) { testfw::reportFailure(__FILE__, __LINE__, "REQUIRE(" #condition ")"); throw testfw::AbortTest(); } } while ( false )

#define CHECK_EQ(actual, expected) \
	testfw::checkEqual((actual), (expected), #actual, #expected, __FILE__, __LINE__)

#define CHECK_NEAR(actual, expected, tolerance) \
	testfw::checkNear(static_cast<double>(actual), static_cast<double>(expected), static_cast<double>(tolerance), #actual, #expected, __FILE__, __LINE__)
