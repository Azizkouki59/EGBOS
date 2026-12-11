// engine/core/seqlock_bytes.h
// EGBOS — race-free payload copies for seqlock-protected shared memory.
//
// Why this exists
// ---------------
// A seqlock reader copies the payload while the writer may be overwriting it,
// then discards the copy if the sequence changed. With plain memcpy that
// concurrent access is a *data race*, which is undefined behaviour in the C++
// memory model (ThreadSanitizer reports it, and an optimiser may legally
// miscompile it). The standard fix (H.-J. Boehm, "Can Seqlocks Get Along With
// Programming Language Memory Models?", MSPC 2012) is to make every payload
// access a relaxed atomic access; the existing acquire/release fences around
// the sequence counter then give exactly the same guarantees as before.
//
// Cost: on x86-64 and AArch64 a relaxed atomic load/store of an aligned
// 8-byte word compiles to a plain mov/ldr/str, so this is the same machine code
// class as memcpy without vectorisation. No allocation, no locks, no clocks.
//
// Rules
// -----
//  - The *shared* side (seqlock region) must be the side accessed atomically.
//    The private side (caller buffer) is accessed with ordinary memcpy.
//  - Word path requires the shared pointer to be 8-byte aligned; otherwise the
//    byte path is used (still race-free, just slower). All EGBOS seqlock
//    payloads are 64-byte aligned, so the word path is the one taken.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace egbos::core {

namespace seqlock_detail {
// 8-byte word type allowed to alias any storage (GCC/Clang may_alias), so the
// word path does not violate strict aliasing on uint8_t payload arrays. The
// __atomic builtins are instrumented by ThreadSanitizer.
typedef std::uint64_t __attribute__((__may_alias__)) alias_u64;
}  // namespace seqlock_detail

// Copy n bytes from private src into the shared seqlock region dst.
inline void seqlock_store_bytes(void* dst_shared, const void* src_private, std::size_t n) noexcept {
    auto* d = static_cast<unsigned char*>(dst_shared);
    const auto* s = static_cast<const unsigned char*>(src_private);
    std::size_t i = 0;
    if ((reinterpret_cast<std::uintptr_t>(d) & 7u) == 0u) {
        for (; i + 8u <= n; i += 8u) {
            std::uint64_t w;
            std::memcpy(&w, s + i, 8u);
            __atomic_store_n(reinterpret_cast<seqlock_detail::alias_u64*>(d + i), w,
                             __ATOMIC_RELAXED);
        }
    }
    for (; i < n; ++i) {
        std::atomic_ref<unsigned char>(d[i]).store(s[i], std::memory_order_relaxed);
    }
}

// Fill n bytes of the shared seqlock region with zero.
inline void seqlock_zero_bytes(void* dst_shared, std::size_t n) noexcept {
    auto* d = static_cast<unsigned char*>(dst_shared);
    std::size_t i = 0;
    if ((reinterpret_cast<std::uintptr_t>(d) & 7u) == 0u) {
        for (; i + 8u <= n; i += 8u) {
            __atomic_store_n(reinterpret_cast<seqlock_detail::alias_u64*>(d + i), std::uint64_t{0},
                             __ATOMIC_RELAXED);
        }
    }
    for (; i < n; ++i) {
        std::atomic_ref<unsigned char>(d[i]).store(0u, std::memory_order_relaxed);
    }
}

// Copy n bytes from the shared seqlock region src into private dst.
inline void seqlock_load_bytes(void* dst_private, const void* src_shared, std::size_t n) noexcept {
    auto* d = static_cast<unsigned char*>(dst_private);
    // atomic_ref needs a non-const referent; loads never modify it.
    auto* s = const_cast<unsigned char*>(static_cast<const unsigned char*>(src_shared));
    std::size_t i = 0;
    if ((reinterpret_cast<std::uintptr_t>(s) & 7u) == 0u) {
        for (; i + 8u <= n; i += 8u) {
            const std::uint64_t w = __atomic_load_n(
                reinterpret_cast<const seqlock_detail::alias_u64*>(s + i), __ATOMIC_RELAXED);
            std::memcpy(d + i, &w, 8u);
        }
    }
    for (; i < n; ++i) {
        d[i] = std::atomic_ref<unsigned char>(s[i]).load(std::memory_order_relaxed);
    }
}

// Scalar field helpers for seqlock-protected metadata.
template <typename T>
inline void seqlock_store(T& shared_field, T v) noexcept {
    std::atomic_ref<T>(shared_field).store(v, std::memory_order_relaxed);
}

template <typename T>
inline T seqlock_load(const T& shared_field) noexcept {
    return std::atomic_ref<T>(const_cast<T&>(shared_field)).load(std::memory_order_relaxed);
}

}  // namespace egbos::core
