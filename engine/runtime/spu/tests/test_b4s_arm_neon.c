/* B4S: the arm64 fast paths added for the Poco X6 build must be bit-identical to the scalar
 * references they replace, for random operands and the edge classes (zeros, denormals, infinities,
 * NaNs, extended-range singles, INT_MIN):
 *   SPU  fceq / fcgt / fcmeq / fcmgt     vs spu_f*_ref        (runtime/spu/spu_helpers.h)
 *        cfltu / csflt / cuflt, every i8 vs spu_c*_ref
 *   PPU  vaddfp / vsubfp / vmaddfp / vnmsubfp / vrsqrtefp, NJ on and off, destination aliasing a source
 *        vcmpeqfp / vcmpgefp / vcmpgtfp with the CR6 nibble  vs vmx_*_ref (runtime/ppu/ppu_vmx.h)
 * Without NEON the public forms are the references, so it passes trivially (and checks it builds).
 *   cc -O2 -I.. -I../.. -I../../.. test_b4s_arm_neon.c -lm -o t && ./t [rounds] */
#include "../spu_helpers.h"
#include "../../ppu/ppu_vmx.h"
#include <stdio.h>
#include <stdlib.h>

static uint64_t s_rng = 0x9E3779B97F4A7C15ull;
static uint32_t rnd32(void)
{
    s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17;
    return (uint32_t)(s_rng >> 16);
}
/* A word biased toward the classes the fast paths patch or must not mishandle. */
static uint32_t word(void)
{
    const uint32_t r = rnd32(), s = rnd32() & 0x80000000u;
    switch (rnd32() % 12) {
    case 0: return s;                                        /* +-0 */
    case 1: return s | (r & 0x7FFFFFu);                      /* denormal / exponent 0 */
    case 2: return s | 0x7F800000u;                          /* infinity / exp 255, frac 0 */
    case 3: return s | 0x7F800000u | (r & 0x7FFFFFu);        /* NaN / extended range */
    case 4: return s | 0x7FC00000u | (r & 0x3FFFFFu);        /* quiet NaN */
    case 5: return 0x80000000u;                              /* INT_MIN */
    case 6: return r & 0xFFFFFFu;                            /* small integers */
    case 7: return s | ((0x60u + (r % 0x40u)) << 23) | (rnd32() & 0x7FFFFFu);   /* mid-range float */
    case 8: return 1u << (r % 32);                           /* powers of two */
    default: return r;
    }
}
static u128 rnd128(void) { u128 r; for (int i = 0; i < 4; i++) r._u32[i] = word(); return r; }

static long s_bad, s_n;
static void check(const char* op, const void* got, const void* ref, u128 a, u128 b, u128 c, int imm)
{
    s_n++;
    if (!memcmp(got, ref, 16)) return;
    const uint32_t* g = (const uint32_t*)got; const uint32_t* f = (const uint32_t*)ref;
    if (s_bad++ < 16)
        printf("MISMATCH %s imm=%d a=%08X %08X %08X %08X b=%08X %08X %08X %08X c=%08X %08X %08X %08X\n"
               "   got=%08X %08X %08X %08X ref=%08X %08X %08X %08X\n", op, imm,
               a._u32[0], a._u32[1], a._u32[2], a._u32[3], b._u32[0], b._u32[1], b._u32[2], b._u32[3],
               c._u32[0], c._u32[1], c._u32[2], c._u32[3], g[0], g[1], g[2], g[3], f[0], f[1], f[2], f[3]);
}

/* SPU code may run with FPCR at round toward zero + flush-to-zero (SPU_FLOAT_RZ); the SPU helpers
 * must give the same words there. The PPU (VMX) checks always run in the default mode. */
#if defined(__aarch64__) && defined(__ARM_NEON) && !defined(SPU_SCALAR_HELPERS)
#define RZ_MODES 2
static void fpcr_mode(int rz) {
    static uint64_t def = ~0ull;
    if (def == ~0ull) __asm__ volatile("mrs %0, fpcr" : "=r"(def));
    __asm__ volatile("msr fpcr, %0" :: "r"(rz ? (uint64_t)SPU_FPCR_RZFZ : def));
}
#else
#define RZ_MODES 1
static void fpcr_mode(int rz) { (void)rz; }
#endif

typedef void (*vmx2)(void*, const void*, const void*, uint32_t);
typedef void (*vmx3)(void*, const void*, const void*, const void*, uint32_t);
typedef uint32_t (*vmxc)(void*, const void*, const void*);

int main(int argc, char** argv)
{
    const long rounds = argc > 1 ? atol(argv[1]) : 2000000L;
#if defined(__ARM_NEON)
    const char* mode = "NEON";
#else
    const char* mode = "scalar (references only)";
#endif
    for (long it = 0; it < rounds; it++) {
        const u128 a = rnd128(), b = rnd128(), c = rnd128();
        u128 g, r;
        /* ---- SPU float compares ---- */
        g = spu_fceq(a, b);  r = spu_fceq_ref(a, b);  check("fceq", &g, &r, a, b, c, 0);
        g = spu_fcgt(a, b);  r = spu_fcgt_ref(a, b);  check("fcgt", &g, &r, a, b, c, 0);
        g = spu_fcmeq(a, b); r = spu_fcmeq_ref(a, b); check("fcmeq", &g, &r, a, b, c, 0);
        g = spu_fcmgt(a, b); r = spu_fcmgt_ref(a, b); check("fcmgt", &g, &r, a, b, c, 0);
        g = spu_fceq(a, a);  r = spu_fceq_ref(a, a);  check("fceq-self", &g, &r, a, a, c, 0);
        /* ---- SPU conversions: every scale; on arm64 also under SPU_FLOAT_RZ's FPCR ---- */
        const int i8 = (int)(it & 0xFF);
        for (int rz = 0; rz < RZ_MODES; rz++) {
            fpcr_mode(rz);
            g = spu_cfltu(a, i8); r = spu_cfltu_ref(a, i8); check(rz ? "cfltu-rz" : "cfltu", &g, &r, a, b, c, i8);
            g = spu_csflt(a, i8); r = spu_csflt_ref(a, i8); check(rz ? "csflt-rz" : "csflt", &g, &r, a, b, c, i8);
            g = spu_cuflt(a, i8); r = spu_cuflt_ref(a, i8); check(rz ? "cuflt-rz" : "cuflt", &g, &r, a, b, c, i8);
            g = spu_fcgt(a, b);   r = spu_fcgt_ref(a, b);   check(rz ? "fcgt-rz" : "fcgt", &g, &r, a, b, c, 0);
        }
        fpcr_mode(0);
        /* ---- PPU VMX floats, big-endian registers; NJ on and off; d aliasing a ---- */
        for (int nj = 0; nj < 2; nj++) {
            const uint32_t vscr = nj ? VMX_NJ : 0;
            uint8_t A[16], B[16], C[16], D1[16], D2[16];
            for (int i = 0; i < 4; i++) { vmx_sw(A, i, a._u32[i]); vmx_sw(B, i, b._u32[i]); vmx_sw(C, i, c._u32[i]); }
            static const struct { const char* n; vmx2 f, ref; } bin[] = {
                {"vaddfp", vmx_vaddfp, vmx_vaddfp_ref}, {"vsubfp", vmx_vsubfp, vmx_vsubfp_ref}};
            for (unsigned k = 0; k < 2; k++) {
                bin[k].f(D1, A, B, vscr); bin[k].ref(D2, A, B, vscr); check(bin[k].n, D1, D2, a, b, c, nj);
            }
            static const struct { const char* n; vmx3 f, ref; } tri[] = {
                {"vmaddfp", vmx_vmaddfp, vmx_vmaddfp_ref}, {"vnmsubfp", vmx_vnmsubfp, vmx_vnmsubfp_ref}};
            for (unsigned k = 0; k < 2; k++) {
                tri[k].f(D1, A, B, C, vscr); tri[k].ref(D2, A, B, C, vscr); check(tri[k].n, D1, D2, a, b, c, nj);
                memcpy(D1, A, 16); memcpy(D2, A, 16);          /* d == a */
                tri[k].f(D1, D1, B, C, vscr); tri[k].ref(D2, D2, B, C, vscr); check(tri[k].n, D1, D2, a, b, c, 10 + nj);
            }
            vmx_vrsqrtefp(D1, B, vscr); vmx_vrsqrtefp_ref(D2, B, vscr); check("vrsqrtefp", D1, D2, a, b, c, nj);
            /* the product cancelling the addend: rounding and signed-zero edges */
            for (int i = 0; i < 4; i++) {
                float x, z; uint32_t ux = vmx_w(A, i), uz = vmx_w(C, i); memcpy(&x, &ux, 4); memcpy(&z, &uz, 4);
                const float p = -(x * z); uint32_t up; memcpy(&up, &p, 4); vmx_sw(B, i, up ^ (rnd32() & 3));
            }
            for (unsigned k = 0; k < 2; k++) {
                tri[k].f(D1, A, B, C, vscr); tri[k].ref(D2, A, B, C, vscr); check(tri[k].n, D1, D2, a, b, c, 20 + nj);
            }
        }
        {
            uint8_t A[16], B[16], D1[16], D2[16];
            for (int i = 0; i < 4; i++) { vmx_sw(A, i, a._u32[i]); vmx_sw(B, i, (it & 1) ? a._u32[i] : b._u32[i]); }
            static const struct { const char* n; vmxc f, ref; } cmp[] = {
                {"vcmpeqfp", vmx_vcmpeqfp, vmx_vcmpeqfp_ref}, {"vcmpgefp", vmx_vcmpgefp, vmx_vcmpgefp_ref},
                {"vcmpgtfp", vmx_vcmpgtfp, vmx_vcmpgtfp_ref}};
            for (unsigned k = 0; k < 3; k++) {
                const uint32_t n1 = cmp[k].f(D1, A, B), n2 = cmp[k].ref(D2, A, B);
                check(cmp[k].n, D1, D2, a, b, c, 0);
                if (n1 != n2) { s_n++; if (s_bad++ < 16) printf("MISMATCH %s CR6 %X vs %X\n", cmp[k].n, n1, n2); }
            }
        }
    }
    printf("test_b4s_arm_neon [%s]: %ld checks, %ld mismatches\n", mode, s_n, s_bad);
    return s_bad != 0;
}
