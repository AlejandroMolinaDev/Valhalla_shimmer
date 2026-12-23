#pragma once

// Counts heap traffic on the calling thread. AllocationCounter.cpp replaces the global operator
// new/delete (and, with glibc, malloc & co.) of the executable it is linked into.

#include <cstddef>

namespace ab::alloctest
{

struct Counts
{
    std::size_t allocations = 0;
    std::size_t frees = 0;
};

/** Zeroes the calling thread's counters and starts counting. */
void startCounting() noexcept;

/** Stops counting and returns what happened on this thread since startCounting(). */
Counts stopCounting() noexcept;

/** True if plain malloc/free calls (e.g. juce::HeapBlock) are seen too, not only new/delete. */
bool countsMalloc() noexcept;

} // namespace ab::alloctest
