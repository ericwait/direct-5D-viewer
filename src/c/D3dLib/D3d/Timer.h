#pragma once

#include <chrono>
#include <cstdint>

// Milliseconds on a monotonic clock. The epoch is unspecified (it is not wall
// time), so only differences between two calls are meaningful.
inline uint64_t GetTimeMs64()
{
	using namespace std::chrono;
	return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}
