// sharc_port.hpp -- what the interpreter needs from the compiler, with portable fallbacks for
// MSVC (the Windows plugins): branch hints, bit scans, inlining, 128-bit integers, and the tail
// calls of the threaded dispatch.
//
// SH_PORTABLE forces every fallback on any compiler, so that the fallback path can be checked
// against the native one where both build (core/SOURCE.md).
#pragma once
#include <cstdint>
#include <type_traits>   // IWYU pragma: keep (Int128)
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

#if (defined(__GNUC__) || defined(__clang__)) && !defined(SH_PORTABLE)
#define SH_LIKELY(x) __builtin_expect(!!(x), 1)
#define SH_UNLIKELY(x) __builtin_expect(!!(x), 0)
#else
#define SH_LIKELY(x) (x)
#define SH_UNLIKELY(x) (x)
#endif

#if defined(__GNUC__) || defined(__clang__)
#define SH_NOINLINE __attribute__((noinline))
#ifndef SH_AI
#define SH_AI __attribute__((always_inline)) inline
#endif
#elif defined(_MSC_VER)
#define SH_NOINLINE __declspec(noinline)
#ifndef SH_AI
#define SH_AI __forceinline
#endif
#else
#define SH_NOINLINE
#ifndef SH_AI
#define SH_AI inline
#endif
#endif

// The threaded dispatch (Core::run_) chains handlers by guaranteed tail calls. Without them it
// would grow the stack by one frame per instruction, so it is left out (SH_NO_THREAD: each
// instruction returns to the sequencer's loop instead; the same results, more CPU).
#if defined(__clang__) && defined(__has_cpp_attribute) && !defined(SH_PORTABLE)
#if __has_cpp_attribute(clang::musttail)
#define SH_MUSTTAIL [[clang::musttail]]
#endif
#endif
#ifndef SH_MUSTTAIL
#define SH_MUSTTAIL
#ifndef SH_NO_THREAD
#define SH_NO_THREAD 1
#endif
#endif

namespace sh {

// count of leading / trailing zero bits; v != 0
#if (defined(__GNUC__) || defined(__clang__)) && !defined(SH_PORTABLE)
SH_AI int clz32(uint32_t v) { return __builtin_clz(v); }
SH_AI int ctz32(uint32_t v) { return __builtin_ctz(v); }
SH_AI int clz64(uint64_t v) { return __builtin_clzll(v); }
#elif defined(_MSC_VER) && !defined(SH_PORTABLE)
SH_AI int clz32(uint32_t v) { unsigned long i; _BitScanReverse(&i, v); return 31 - (int)i; }
SH_AI int ctz32(uint32_t v) { unsigned long i; _BitScanForward(&i, v); return (int)i; }
SH_AI int clz64(uint64_t v) { unsigned long i; _BitScanReverse64(&i, v); return 63 - (int)i; }
#else
SH_AI int clz64(uint64_t v) { int n = 0; while (!(v >> 63)) { v <<= 1; ++n; } return n; }
SH_AI int clz32(uint32_t v) { return clz64(v) - 32; }
SH_AI int ctz32(uint32_t v) { int n = 0; while (!(v & 1)) { v >>= 1; ++n; } return n; }
#endif

#if defined(__SIZEOF_INT128__) && !defined(SH_PORTABLE)
using i128 = __int128;
using u128 = unsigned __int128;
#else
// Two's complement 128-bit integers in two words, with the operations the interpreter uses
// (sharc_arith.hpp: the 80-bit MR accumulators, float significands). Same layout as __int128 on a
// little-endian target.
template <bool S> struct alignas(16) Int128 {
    uint64_t lo = 0, hi = 0;
    constexpr Int128() = default;
    template <class T, class = std::enable_if_t<std::is_integral<T>::value>>
    constexpr Int128(T v) : lo((uint64_t)v), hi(std::is_signed<T>::value && v < 0 ? ~0ull : 0) {}
    explicit constexpr Int128(const Int128<!S>& o) : lo(o.lo), hi(o.hi) {}
    template <class T, class = std::enable_if_t<std::is_integral<T>::value>>
    explicit constexpr operator T() const { return (T)lo; }
    explicit constexpr operator bool() const { return (lo | hi) != 0; }

    friend constexpr Int128 operator+(Int128 a, Int128 b) { Int128 r; r.lo = a.lo + b.lo; r.hi = a.hi + b.hi + (r.lo < a.lo); return r; }
    friend constexpr Int128 operator-(Int128 a, Int128 b) { Int128 r; r.lo = a.lo - b.lo; r.hi = a.hi - b.hi - (a.lo < b.lo); return r; }
    friend constexpr Int128 operator-(Int128 a) { return Int128() - a; }
    friend constexpr Int128 operator~(Int128 a) { Int128 r; r.lo = ~a.lo; r.hi = ~a.hi; return r; }
    friend constexpr Int128 operator&(Int128 a, Int128 b) { Int128 r; r.lo = a.lo & b.lo; r.hi = a.hi & b.hi; return r; }
    friend constexpr Int128 operator|(Int128 a, Int128 b) { Int128 r; r.lo = a.lo | b.lo; r.hi = a.hi | b.hi; return r; }
    friend constexpr Int128 operator*(Int128 a, Int128 b)           // the low 128 bits of the product
    {
        uint64_t a0 = a.lo & 0xFFFFFFFFu, a1 = a.lo >> 32, b0 = b.lo & 0xFFFFFFFFu, b1 = b.lo >> 32;
        uint64_t p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
        uint64_t mid = (p00 >> 32) + (p01 & 0xFFFFFFFFu) + (p10 & 0xFFFFFFFFu);
        Int128 r;
        r.lo = (p00 & 0xFFFFFFFFu) | (mid << 32);
        r.hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32) + a.lo * b.hi + a.hi * b.lo;
        return r;
    }
    friend constexpr Int128 operator<<(Int128 a, int n)
    {
        Int128 r;
        if (n == 0) return a;
        if (n >= 64) { r.hi = a.lo << (n - 64); r.lo = 0; }
        else { r.hi = (a.hi << n) | (a.lo >> (64 - n)); r.lo = a.lo << n; }
        return r;
    }
    friend constexpr Int128 operator>>(Int128 a, int n)             // arithmetic when signed
    {
        Int128 r;
        if (n == 0) return a;
        const uint64_t fill = S && (int64_t)a.hi < 0 ? ~0ull : 0;
        if (n >= 64) { r.lo = n == 64 ? a.hi : (S ? (uint64_t)((int64_t)a.hi >> (n - 64)) : a.hi >> (n - 64)); r.hi = fill; }
        else { r.lo = (a.lo >> n) | (a.hi << (64 - n)); r.hi = S ? (uint64_t)((int64_t)a.hi >> n) : a.hi >> n; }
        return r;
    }
    friend constexpr bool operator==(Int128 a, Int128 b) { return a.lo == b.lo && a.hi == b.hi; }
    friend constexpr bool operator!=(Int128 a, Int128 b) { return !(a == b); }
    friend constexpr bool operator<(Int128 a, Int128 b)
    {
        if (a.hi != b.hi) return S ? (int64_t)a.hi < (int64_t)b.hi : a.hi < b.hi;
        return a.lo < b.lo;
    }
    friend constexpr bool operator>(Int128 a, Int128 b) { return b < a; }
    friend constexpr bool operator<=(Int128 a, Int128 b) { return !(b < a); }
    friend constexpr bool operator>=(Int128 a, Int128 b) { return !(a < b); }
    constexpr Int128& operator+=(Int128 b) { return *this = *this + b; }
    constexpr Int128& operator-=(Int128 b) { return *this = *this - b; }
    constexpr Int128& operator&=(Int128 b) { return *this = *this & b; }
    constexpr Int128& operator|=(Int128 b) { return *this = *this | b; }
    constexpr Int128& operator<<=(int n) { return *this = *this << n; }
    constexpr Int128& operator>>=(int n) { return *this = *this >> n; }
};
using i128 = Int128<true>;
using u128 = Int128<false>;
#endif

}  // namespace sh
