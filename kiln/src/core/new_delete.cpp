// Counting replacements for the global operator new / operator delete (HANDBOOK A-032). Compiled into each
// executable that links Kiln (not the static library), because replacement allocation functions must be linked
// into the program and the linker wouldn't pull an unreferenced object out of the archive. Compiles to nothing
// without KILN_TRACK_ALLOCATIONS.
//
// Every replaceable form is defined, so allocations and deallocations always pair up with the same allocator:
// malloc/free, or the platform's aligned allocator for over-aligned types.

#if defined(KILN_TRACK_ALLOCATIONS)

#include "kiln/core/alloc_tracker.hpp"

#include <cstddef>
#include <cstdlib>
#include <limits>
#include <new>

namespace {

void* allocate(std::size_t size)
{
    kiln::detail::count_heap_allocation();
    const std::size_t bytes = size == 0 ? 1 : size; // new must return a unique pointer even for 0 bytes
    // The standard loop: retry after the new-handler frees memory; without one, report failure.
    for (;;) {
        if (void* p = std::malloc(bytes)) { // NOLINT(cppcoreguidelines-no-malloc): this *is* operator new
            return p;
        }
        const std::new_handler handler = std::get_new_handler();
        if (handler == nullptr) {
            throw std::bad_alloc{};
        }
        handler();
    }
}

void* allocate_aligned(std::size_t size, std::align_val_t alignment)
{
    kiln::detail::count_heap_allocation();
    const auto align = static_cast<std::size_t>(alignment);
    const std::size_t requested = size == 0 ? 1 : size;
    if (requested > std::numeric_limits<std::size_t>::max() - (align - 1)) {
        throw std::bad_alloc{}; // rounding up would wrap around to a tiny size
    }
    // aligned_alloc needs a size that is a multiple of the alignment.
    const std::size_t bytes = (requested + align - 1) / align * align;
    for (;;) {
#if defined(_WIN32)
        void* p = _aligned_malloc(bytes, align);
#else
        void* p = std::aligned_alloc(align, bytes); // NOLINT(cppcoreguidelines-no-malloc): this *is* operator new
#endif
        if (p != nullptr) {
            return p;
        }
        const std::new_handler handler = std::get_new_handler();
        if (handler == nullptr) {
            throw std::bad_alloc{};
        }
        handler();
    }
}

void deallocate(void* p) noexcept
{
    std::free(p); // NOLINT(cppcoreguidelines-no-malloc): pairs with allocate()
}

void deallocate_aligned(void* p) noexcept
{
#if defined(_WIN32)
    _aligned_free(p); // memory from _aligned_malloc must not go to free()
#else
    std::free(p); // NOLINT(cppcoreguidelines-no-malloc): pairs with allocate_aligned()
#endif
}

} // namespace

// NOLINTBEGIN(cert-dcl54-cpp,misc-new-delete-overloads,hicpp-new-delete-operators): global replacements, all forms

void* operator new(std::size_t size)
{
    return allocate(size);
}
void* operator new[](std::size_t size)
{
    return allocate(size);
}
void* operator new(std::size_t size, const std::nothrow_t& /*tag*/) noexcept
{
    try {
        return allocate(size);
    } catch (...) {
        return nullptr;
    }
}
void* operator new[](std::size_t size, const std::nothrow_t& /*tag*/) noexcept
{
    try {
        return allocate(size);
    } catch (...) {
        return nullptr;
    }
}
void* operator new(std::size_t size, std::align_val_t alignment)
{
    return allocate_aligned(size, alignment);
}
void* operator new[](std::size_t size, std::align_val_t alignment)
{
    return allocate_aligned(size, alignment);
}
void* operator new(std::size_t size, std::align_val_t alignment, const std::nothrow_t& /*tag*/) noexcept
{
    try {
        return allocate_aligned(size, alignment);
    } catch (...) {
        return nullptr;
    }
}
void* operator new[](std::size_t size, std::align_val_t alignment, const std::nothrow_t& /*tag*/) noexcept
{
    try {
        return allocate_aligned(size, alignment);
    } catch (...) {
        return nullptr;
    }
}

void operator delete(void* p) noexcept
{
    deallocate(p);
}
void operator delete[](void* p) noexcept
{
    deallocate(p);
}
void operator delete(void* p, std::size_t /*size*/) noexcept
{
    deallocate(p);
}
void operator delete[](void* p, std::size_t /*size*/) noexcept
{
    deallocate(p);
}
void operator delete(void* p, const std::nothrow_t& /*tag*/) noexcept
{
    deallocate(p);
}
void operator delete[](void* p, const std::nothrow_t& /*tag*/) noexcept
{
    deallocate(p);
}
void operator delete(void* p, std::align_val_t /*alignment*/) noexcept
{
    deallocate_aligned(p);
}
void operator delete[](void* p, std::align_val_t /*alignment*/) noexcept
{
    deallocate_aligned(p);
}
void operator delete(void* p, std::size_t /*size*/, std::align_val_t /*alignment*/) noexcept
{
    deallocate_aligned(p);
}
void operator delete[](void* p, std::size_t /*size*/, std::align_val_t /*alignment*/) noexcept
{
    deallocate_aligned(p);
}
void operator delete(void* p, std::align_val_t /*alignment*/, const std::nothrow_t& /*tag*/) noexcept
{
    deallocate_aligned(p);
}
void operator delete[](void* p, std::align_val_t /*alignment*/, const std::nothrow_t& /*tag*/) noexcept
{
    deallocate_aligned(p);
}

// NOLINTEND(cert-dcl54-cpp,misc-new-delete-overloads,hicpp-new-delete-operators)

#endif
