#include "AllocationCounter.h"

#include <cstdlib>
#include <new>

#if defined(_MSC_VER)
    #include <malloc.h>
#endif

// Sanitizers bring their own malloc: leave it alone there.
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
    #define AB_SANITIZED 1
#elif defined(__has_feature)
    #if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
        #define AB_SANITIZED 1
    #endif
#endif

#if defined(__GLIBC__) && ! defined(AB_SANITIZED)
    #define AB_HOOK_MALLOC 1
extern "C"
{
    void* __libc_malloc (std::size_t);
    void* __libc_calloc (std::size_t, std::size_t);
    void* __libc_realloc (void*, std::size_t);
    void* __libc_memalign (std::size_t, std::size_t);
    void __libc_free (void*);
}
#endif

namespace
{
    thread_local bool counting = false;
    thread_local ab::alloctest::Counts counts;

    void noteAllocation() noexcept
    {
        if (counting)
            ++counts.allocations;
    }

    void noteFree (const void* p) noexcept
    {
        if (counting && p != nullptr)
            ++counts.frees;
    }

    // The untracked allocator underneath, so that nothing is counted twice.
    void* rawMalloc (std::size_t size) noexcept
    {
#if AB_HOOK_MALLOC
        return __libc_malloc (size);
#else
        return std::malloc (size);
#endif
    }

    void rawFree (void* p) noexcept
    {
#if AB_HOOK_MALLOC
        __libc_free (p);
#else
        std::free (p);
#endif
    }

    void* allocate (std::size_t size) noexcept
    {
        noteAllocation();
        return rawMalloc (size != 0 ? size : 1);
    }

    void deallocate (void* p) noexcept
    {
        noteFree (p);
        rawFree (p);
    }

    void* allocateAligned (std::size_t size, std::align_val_t alignment) noexcept
    {
        noteAllocation();
        auto align = static_cast<std::size_t> (alignment);
        if (size == 0)
            size = 1;
#if defined(_MSC_VER)
        return _aligned_malloc (size, align);
#else
        if (align < sizeof (void*))
            align = sizeof (void*);
        void* p = nullptr;
        return posix_memalign (&p, align, size) == 0 ? p : nullptr;
#endif
    }

    void deallocateAligned (void* p) noexcept
    {
        noteFree (p);
#if defined(_MSC_VER)
        _aligned_free (p);
#else
        rawFree (p);
#endif
    }

    void* orThrow (void* p)
    {
        if (p == nullptr)
            throw std::bad_alloc();
        return p;
    }
} // namespace

namespace ab::alloctest
{

void startCounting() noexcept
{
    counts = {};
    counting = true;
}

Counts stopCounting() noexcept
{
    counting = false;
    return counts;
}

bool countsMalloc() noexcept
{
#if AB_HOOK_MALLOC
    return true;
#else
    return false;
#endif
}

} // namespace ab::alloctest

// --- operator new / delete ----------------------------------------------------------------------

void* operator new (std::size_t n) { return orThrow (allocate (n)); }
void* operator new[] (std::size_t n) { return orThrow (allocate (n)); }
void* operator new (std::size_t n, const std::nothrow_t&) noexcept { return allocate (n); }
void* operator new[] (std::size_t n, const std::nothrow_t&) noexcept { return allocate (n); }
void* operator new (std::size_t n, std::align_val_t a) { return orThrow (allocateAligned (n, a)); }
void* operator new[] (std::size_t n, std::align_val_t a) { return orThrow (allocateAligned (n, a)); }
void* operator new (std::size_t n, std::align_val_t a, const std::nothrow_t&) noexcept { return allocateAligned (n, a); }
void* operator new[] (std::size_t n, std::align_val_t a, const std::nothrow_t&) noexcept { return allocateAligned (n, a); }

void operator delete (void* p) noexcept { deallocate (p); }
void operator delete[] (void* p) noexcept { deallocate (p); }
void operator delete (void* p, std::size_t) noexcept { deallocate (p); }
void operator delete[] (void* p, std::size_t) noexcept { deallocate (p); }
void operator delete (void* p, const std::nothrow_t&) noexcept { deallocate (p); }
void operator delete[] (void* p, const std::nothrow_t&) noexcept { deallocate (p); }
void operator delete (void* p, std::align_val_t) noexcept { deallocateAligned (p); }
void operator delete[] (void* p, std::align_val_t) noexcept { deallocateAligned (p); }
void operator delete (void* p, std::size_t, std::align_val_t) noexcept { deallocateAligned (p); }
void operator delete[] (void* p, std::size_t, std::align_val_t) noexcept { deallocateAligned (p); }
void operator delete (void* p, std::align_val_t, const std::nothrow_t&) noexcept { deallocateAligned (p); }
void operator delete[] (void* p, std::align_val_t, const std::nothrow_t&) noexcept { deallocateAligned (p); }

// --- glibc malloc family ------------------------------------------------------------------------
#if AB_HOOK_MALLOC
extern "C"
{
    void* malloc (std::size_t n) noexcept
    {
        noteAllocation();
        return __libc_malloc (n);
    }

    void* calloc (std::size_t count, std::size_t size) noexcept
    {
        noteAllocation();
        return __libc_calloc (count, size);
    }

    void* realloc (void* p, std::size_t n) noexcept
    {
        noteAllocation();
        return __libc_realloc (p, n);
    }

    void* aligned_alloc (std::size_t alignment, std::size_t n) noexcept
    {
        noteAllocation();
        return __libc_memalign (alignment, n);
    }

    void free (void* p) noexcept
    {
        noteFree (p);
        __libc_free (p);
    }
}
#endif
