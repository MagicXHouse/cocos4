#pragma once

#include <cstdint>

// Only compiled into the standalone fault-injection executable.
namespace cc::scene::instanceTableTest {

inline uint64_t lastIdFloor = 0;
inline uint64_t initialVersion = 1;
inline uint64_t initialBatch = 0;
inline uint64_t maxRows = UINT32_MAX;
inline uint64_t maxSlots = UINT32_MAX;
inline uint32_t maxGeneration = UINT32_MAX;
inline int reservesBeforeFailure = -1;

} // namespace cc::scene::instanceTableTest
