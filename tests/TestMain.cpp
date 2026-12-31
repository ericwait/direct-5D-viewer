////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#include "TestFramework.h"

#ifdef _WIN32
#include <Windows.h>
#include <crtdbg.h>
#endif

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <mutex>
#include <vector>

namespace
{
	struct TestCase
	{
		const char* suite;
		const char* name;
		testfw::TestFunc func;
	};

	// Function-local static so registration works regardless of translation unit
	// initialization order.
	std::vector<TestCase>& registry()
	{
		static std::vector<TestCase> tests;
		return tests;
	}

	std::atomic<int> gCurrentFailures(0);
	std::mutex gOutputMutex;

	// Never block a headless run on a modal error/assert dialog (those only
	// exist on Windows; elsewhere there is nothing to turn off).
	void disableErrorDialogs()
	{
#ifdef _WIN32
		SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
		_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);

		// These expand to nothing outside of debug CRT builds
		_CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
		_CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
		_CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
		_CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
#endif
	}
}

testfw::Registrar::Registrar(const char* suite, const char* name, TestFunc func)
{
	registry().push_back(TestCase{suite, name, func});
}

void testfw::reportFailure(const char* file, int line, const std::string& message)
{
	++gCurrentFailures;

	std::lock_guard<std::mutex> lock(gOutputMutex);
	std::printf("  %s(%d): %s\n", file, line, message.c_str());
	std::fflush(stdout);
}

int testfw::runAll(const std::string& filter)
{
	int numRun = 0;
	int numFailed = 0;

	for ( const TestCase& test : registry() )
	{
		const std::string fullName = std::string(test.suite) + "." + test.name;
		if ( !filter.empty() && fullName.find(filter) == std::string::npos )
			continue;

		std::printf("[ RUN    ] %s\n", fullName.c_str());
		std::fflush(stdout);

		gCurrentFailures = 0;
		try
		{
			test.func();
		}
		catch ( const testfw::AbortTest& )
		{
			// Failure was already recorded by REQUIRE
		}
		catch ( const std::exception& e )
		{
			testfw::reportFailure(__FILE__, __LINE__, std::string("unexpected exception: ") + e.what());
		}
		catch ( ... )
		{
			testfw::reportFailure(__FILE__, __LINE__, "unexpected non-standard exception");
		}

		++numRun;
		const bool passed = (gCurrentFailures == 0);
		if ( !passed )
			++numFailed;

		std::printf("[ %s ] %s\n", passed ? "    OK" : "FAILED", fullName.c_str());
		std::fflush(stdout);
	}

	std::printf("\n%d test case(s) run, %d failed\n", numRun, numFailed);
	if ( numRun == 0 )
	{
		std::printf("No test cases matched\n");
		return 1;
	}

	return numFailed;
}

// Usage: D3dLibTests [filter]   (filter is a substring of "Suite.Name")
int main(int argc, char* argv[])
{
	disableErrorDialogs();

	const std::string filter = (argc > 1) ? argv[1] : "";
	return (testfw::runAll(filter) == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
