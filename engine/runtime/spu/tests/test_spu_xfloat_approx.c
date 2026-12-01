/* B4S research: the approximate SPU float mode (SPU_XFLOAT_APPROX_SWITCH in spu_helpers.h).
 *
 *   cc -O2 -msse4.1 -I.. -I../../../include test_spu_xfloat_approx.c -o t && ./t
 *   (arm64: the NEON path; build with the NDK and run on a device)
 *
 * 1. No NaN/Inf: 4M random operand words over the whole encoding space (incl. exponent 0 and 255, the
 *    SPU's denormal-zeros and extended range) through fa/fs/fm/fma/fms/fnms in approximate mode: no
 *    result may have biased exponent 255 other than the clamp value +-FLT_MAX.
 * 2. Distance to exact for ordinary operands (normal, |x| in [2^-60, 2^60]): the approximate result is
 *    within a few ulp of the exact one (RN vs RZ is <= 1 ulp for fa/fm; unfused fma on x86 can be 2).
 * 3. Shadow mode is exercised by test_spu_xfloat_shadow (same file, -DSPU_XFLOAT_SHADOW): it must return
 *    the exact result and count the differing lanes.
 */
#ifndef SPU_XFLOAT_APPROX_SWITCH
#define SPU_XFLOAT_APPROX_SWITCH 1
#endif
#include "spu_helpers.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int g_spu_xfloat_approx;
unsigned long long g_spu_xfloat_shadow[4][10];
void spu__ap_note_site(void* ret, unsigned long long n) { (void)ret; (void)n; }

static uint64_t s_rng = 88172645463325252ull;
static uint32_t rnd(void) { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17; return (uint32_t)s_rng; }
static uint32_t rnd_any(void)
{
    uint32_t w = rnd();
    switch (rnd() & 7) {                       /* bias towards the edges of the encoding */
    case 0: return w & 0x807FFFFFu;            /* exponent 0 */
    case 1: return w | 0x7F800000u;            /* exponent 255 */
    case 2: return (w & 0x80000000u) | 0x7F7FFFFFu;
    default: return w;
    }
}
static uint32_t rnd_normal(void)
{
    const uint32_t e = 127u - 60u + (rnd() % 121u);   /* 2^-60 .. 2^60 */
    return (rnd() & 0x807FFFFFu) | (e << 23);
}
static u128 vec(uint32_t (*f)(void)) { u128 v; for (int i = 0; i < 4; i++) v._u32[i] = f(); return v; }
static int bad_word(uint32_t w) { return (w & 0x7F800000u) == 0x7F800000u; }   /* Inf/NaN on the host */
static uint32_t ulp(uint32_t a, uint32_t b)
{
    if ((a ^ b) & 0x80000000u) return (a & 0x7FFFFFFFu) + (b & 0x7FFFFFFFu);
    const uint32_t x = a & 0x7FFFFFFFu, y = b & 0x7FFFFFFFu;
    return x > y ? x - y : y - x;
}

int main(void)
{
    int fail = 0;
    g_spu_xfloat_approx = 1;
    unsigned long long nonfinite = 0, n = 0;
    for (int i = 0; i < 1000000; i++) {
        const u128 a = vec(rnd_any), b = vec(rnd_any), c = vec(rnd_any);
        const u128 r[6] = { spu_fa(a, b), spu_fs(a, b), spu_fm(a, b), spu_fma(a, b, c), spu_fms(a, b, c), spu_fnms(a, b, c) };
        for (int k = 0; k < 6; k++) for (int l = 0; l < 4; l++) { n++; nonfinite += bad_word(r[k]._u32[l]); }
    }
#ifndef SPU_XFLOAT_SHADOW
    printf("approx, any operands: %llu results, %llu Inf/NaN\n", n, nonfinite);
    if (nonfinite) fail = 1;
#else
    printf("shadow (returns exact, where extended-range results are legal): %llu results, %llu extended\n", n, nonfinite);
    if (g_spu_xfloat_shadow[0][0] == 0 || g_spu_xfloat_shadow[3][0] == 0) fail = 1;   /* it must count */
#endif

    const char* names[6] = { "fa", "fs", "fm", "fma", "fms", "fnms" };
    uint32_t maxd[6] = { 0 };
    unsigned long long diff[6] = { 0 };
    for (int i = 0; i < 300000; i++) {
        const u128 a = vec(rnd_normal), b = vec(rnd_normal), c = vec(rnd_normal);
        g_spu_xfloat_approx = 1;
        const u128 q[6] = { spu_fa(a, b), spu_fs(a, b), spu_fm(a, b), spu_fma(a, b, c), spu_fms(a, b, c), spu_fnms(a, b, c) };
        g_spu_xfloat_approx = 0;
        const u128 e[6] = { spu_fa(a, b), spu_fs(a, b), spu_fm(a, b), spu_fma(a, b, c), spu_fms(a, b, c), spu_fnms(a, b, c) };
        for (int k = 0; k < 6; k++) for (int l = 0; l < 4; l++) {
            const uint32_t x = e[k]._u32[l], y = q[k]._u32[l];
            if (x == y) continue;
            /* exact result in the extended range or tiny (flushed): the clamp/zero rules apply, skip */
            if ((x & 0x7F800000u) == 0x7F800000u || (x & 0x7F800000u) == 0 || (y & 0x7F800000u) == 0) continue;
            diff[k]++;
            const uint32_t d = ulp(x, y);
            if (d > maxd[k]) maxd[k] = d;
        }
    }
    for (int k = 0; k < 6; k++) {
        /* fa/fs/fm: RN vs RZ <= 1 ulp. fma family: fused (arm64) <= 1, unfused (x86) can be 2 plus
         * cancellation, so only fa/fs/fm are held to the bound; fma is reported. */
        printf("ordinary operands, %-4s: %llu lanes differ from exact, max %u ulp\n", names[k], diff[k], maxd[k]);
        if (k < 3 && maxd[k] > 1) fail = 1;
    }
#ifdef SPU_XFLOAT_SHADOW
    printf("shadow counters: fa lanes %llu differ %llu, fma lanes %llu differ %llu\n", g_spu_xfloat_shadow[0][0],
           g_spu_xfloat_shadow[0][1], g_spu_xfloat_shadow[3][0], g_spu_xfloat_shadow[3][1]);
#endif
    printf(fail ? "FAILED\n" : "all passed\n");
    return fail;
}
