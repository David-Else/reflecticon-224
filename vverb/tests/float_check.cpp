// The host-float fast path (hf_add / hf_mul, sharc_arith.hpp) against the software float path,
// on edge operands (zeros, denormals, extremes, Inf/NaN, near-overflow / near-underflow) and
// random ones.  Built with SH_SOFT_FLOAT so fadd_op / fmul_op are the software path alone.
// Every case where the fast path claims a result must equal the software result and flags.
#define SH_SOFT_FLOAT 1
#include "../core/sharc/sharc_arith.hpp"
#include <cfenv>
#include <random>
#include <vector>
using namespace sh;

int main()
{
    std::fesetround(FE_TOWARDZERO);
    std::vector<uint32_t> edge;
    for (uint32_t s : {0u, 0x80000000u})
        for (uint32_t e : {0u, 1u, 2u, 23u, 24u, 25u, 100u, 126u, 127u, 128u, 150u, 200u, 252u, 253u, 254u, 255u})
            for (uint32_t m : {0u, 1u, 2u, 0x400000u, 0x7FFFFEu, 0x7FFFFFu, 0x123456u})
                edge.push_back(s | e << 23 | m);
    std::mt19937_64 rng(1);
    uint64_t n = 0, claimed = 0, bad = 0;
    auto one = [&](uint32_t x, uint32_t y) {
        uint32_t r, fl;
        ++n;
        if (hf_add<false>(x, y, r, fl)) { ++claimed; FR s = fadd_op(x, y, 0x81); if (s.r != r || s.fl != fl || s.stk) { if (bad++ < 10) std::printf("add %08x %08x: fast %08x/%x soft %08x/%x/%x\n", x, y, r, fl, s.r, s.fl, s.stk); } }
        if (hf_add<true>(x, y, r, fl)) { ++claimed; FR s = fadd_op(x, y, 0x82); if (s.r != r || s.fl != fl || s.stk) { if (bad++ < 10) std::printf("sub %08x %08x: fast %08x/%x soft %08x/%x/%x\n", x, y, r, fl, s.r, s.fl, s.stk); } }
        if (hf_mul(x, y, r, fl)) { ++claimed; FR s = fmul_op(x, y); if (s.r != r || s.fl != fl || s.stk) { if (bad++ < 10) std::printf("mul %08x %08x: fast %08x/%x soft %08x/%x/%x\n", x, y, r, fl, s.r, s.fl, s.stk); } }
    };
    for (uint32_t x : edge) for (uint32_t y : edge) one(x, y);
    for (int k = 0; k < 20000000; ++k) {
        uint64_t v = rng();
        uint32_t x = (uint32_t)v, y = (uint32_t)(v >> 32);
        if (k & 1) y = (y & 0x807FFFFFu) | (((x >> 23) & 0xFF) + ((y >> 23) & 7) - 3) % 256 << 23;   // close exponents
        if (k % 7 == 0) y = x ^ 0x80000000u ^ (y & 3);                                          // cancellation
        one(x, y);
    }
    std::printf("float_check: %llu operand pairs, %llu fast-path results, %llu mismatches\n",
                (unsigned long long)n, (unsigned long long)claimed, (unsigned long long)bad);
    return bad != 0;
}
