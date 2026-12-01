/* B4S research (research/spu-xfloat): SPU_XFLOAT_APPROX_SWITCH, a per-TU opt-in. In a TU built with it,
 * spu_fa/fs/fm/fma/fms/fnms check g_spu_xfloat_approx at run time and, when it is set, use the host's own
 * single-precision ops (round to nearest, not the SPU's truncation) with the SPU's range rules applied to
 * the operands and the result instead of per-lane exactness:
 *  - an operand with biased exponent 0 is +0 (the SPU has no denormals);
 *  - an operand with biased exponent 255 is +-FLT_MAX (the SPU has no Inf/NaN; its extended range is
 *    clamped, so Inf-Inf, Inf*0 and NaN cannot arise);
 *  - a result with biased exponent 0 is +0, one that overflowed is +-FLT_MAX.
 * So the mode cannot create NaN or Inf from any input. It differs from the exact helpers by rounding
 * (RN vs RZ, <= 1 ulp per op) and by the clamp of extended-range values. fma is fused on arm64 (vfmaq)
 * and unfused on x86 (SSE4.1 has no FMA): the x86 A/B does not exercise arm64's rounding of fma.
 * Off (0) the exact helpers above run unchanged.
 *
 * SPU_XFLOAT_SHADOW (implies the switch): every switched op computes both forms, returns the EXACT one
 * (behaviour unchanged) and counts, per op kind, lanes, lanes that differ (and their ulp distance),
 * exact results in the extended range (biased exponent 255), operands in the extended range, raw approx
 * results that were Inf/NaN before the clamp, and Inf*0-shaped multiplies (an extended-range factor times
 * a zero). g_spu_xfloat_shadow[] lives in spu_workload.c and is written to <xfloat CTL>.stats. */
#if defined(SPU_XFLOAT_SHADOW) && !defined(SPU_XFLOAT_APPROX_SWITCH)
#define SPU_XFLOAT_APPROX_SWITCH 1
#endif
#ifdef SPU_XFLOAT_APPROX_SWITCH
#ifdef __cplusplus
extern "C" {
#endif
extern int g_spu_xfloat_approx;
/* per op kind (0 fa, 1 fs, 2 fm, 3 fma/fms/fnms): lanes, differ, ulp_sum, ulp_max, exact_ext, in_ext,
 * approx_nonfinite_raw, inf_times_zero, signed_zero (+0 vs -0 only), opposite_sign (non-zero, signs differ);
 * ulp_sum/ulp_max count only same-sign differences */
extern unsigned long long g_spu_xfloat_shadow[4][10];
/* the lifted code that produced extended-range exact results (spu_workload.c, written to the stats file) */
void spu__ap_note_site(void* ret, unsigned long long n);
#ifdef __cplusplus
}
#endif
#define SPU__AP_SIGN 0x80000000u
#define SPU__AP_EXP  0x7F800000u
#define SPU__AP_MAXF 0x7F7FFFFFu
#if defined(__ARM_NEON)
static inline uint32x4_t spu__ap_fix(uint32x4_t x) {       /* exp 0 -> +0, exp 255 -> +-FLT_MAX */
    const uint32x4_t e = vandq_u32(x, vdupq_n_u32(SPU__AP_EXP));
    const uint32x4_t big = vceqq_u32(e, vdupq_n_u32(SPU__AP_EXP));
    const uint32x4_t z = vceqq_u32(e, vdupq_n_u32(0));
    x = vbslq_u32(big, vorrq_u32(vandq_u32(x, vdupq_n_u32(SPU__AP_SIGN)), vdupq_n_u32(SPU__AP_MAXF)), x);
    return vbicq_u32(x, z);
}
static inline float32x4_t spu__ap_in(const u128* v) { return vreinterpretq_f32_u32(spu__ap_fix(vld1q_u32(v->_u32))); }
static inline u128 spu__ap_out(float32x4_t f) { u128 r; vst1q_u32(r._u32, spu__ap_fix(vreinterpretq_u32_f32(f))); return r; }
static inline u128 spu__ap_raw(float32x4_t f) { u128 r; vst1q_u32(r._u32, vreinterpretq_u32_f32(f)); return r; }
static inline float32x4_t spu__ap_fa_f(u128 a, u128 b) { return vaddq_f32(spu__ap_in(&a), spu__ap_in(&b)); }
static inline float32x4_t spu__ap_fs_f(u128 a, u128 b) { return vsubq_f32(spu__ap_in(&a), spu__ap_in(&b)); }
static inline float32x4_t spu__ap_fm_f(u128 a, u128 b) { return vmulq_f32(spu__ap_in(&a), spu__ap_in(&b)); }
static inline float32x4_t spu__ap_fma_f(u128 a, u128 b, u128 c, int negp, int negc) {
    float32x4_t x = spu__ap_in(&a), y = spu__ap_in(&b), z = spu__ap_in(&c);
    if (negp) x = vnegq_f32(x);
    if (negc) z = vnegq_f32(z);
    return vfmaq_f32(z, x, y);                                /* fused */
}
#else
#include <smmintrin.h>
typedef __m128 spu__ap_vec;
static inline __m128i spu__ap_fix(__m128i x) {
    const __m128i e = _mm_and_si128(x, _mm_set1_epi32((int)SPU__AP_EXP));
    const __m128i big = _mm_cmpeq_epi32(e, _mm_set1_epi32((int)SPU__AP_EXP));
    const __m128i z = _mm_cmpeq_epi32(e, _mm_setzero_si128());
    const __m128i clamp = _mm_or_si128(_mm_and_si128(x, _mm_set1_epi32((int)SPU__AP_SIGN)), _mm_set1_epi32((int)SPU__AP_MAXF));
    x = _mm_blendv_epi8(x, clamp, big);
    return _mm_andnot_si128(z, x);
}
static inline __m128 spu__ap_in(const u128* v) { return _mm_castsi128_ps(spu__ap_fix(_mm_loadu_si128((const __m128i*)v->_u32))); }
static inline u128 spu__ap_out(__m128 f) { u128 r; _mm_storeu_si128((__m128i*)r._u32, spu__ap_fix(_mm_castps_si128(f))); return r; }
static inline u128 spu__ap_raw(__m128 f) { u128 r; _mm_storeu_si128((__m128i*)r._u32, _mm_castps_si128(f)); return r; }
static inline __m128 spu__ap_fa_f(u128 a, u128 b) { return _mm_add_ps(spu__ap_in(&a), spu__ap_in(&b)); }
static inline __m128 spu__ap_fs_f(u128 a, u128 b) { return _mm_sub_ps(spu__ap_in(&a), spu__ap_in(&b)); }
static inline __m128 spu__ap_fm_f(u128 a, u128 b) { return _mm_mul_ps(spu__ap_in(&a), spu__ap_in(&b)); }
static inline __m128 spu__ap_fma_f(u128 a, u128 b, u128 c, int negp, int negc) {
    __m128 p = _mm_mul_ps(spu__ap_in(&a), spu__ap_in(&b));   /* not fused: SSE4.1 has no FMA */
    __m128 z = spu__ap_in(&c);
    if (negp) p = _mm_xor_ps(p, _mm_set1_ps(-0.0f));
    if (negc) z = _mm_xor_ps(z, _mm_set1_ps(-0.0f));
    return _mm_add_ps(p, z);
}
#endif
#define spu__ap_fa(a, b)            spu__ap_out(spu__ap_fa_f(a, b))
#define spu__ap_fs(a, b)            spu__ap_out(spu__ap_fs_f(a, b))
#define spu__ap_fm(a, b)            spu__ap_out(spu__ap_fm_f(a, b))
#define spu__ap_fma(a, b, c, p, n)  spu__ap_out(spu__ap_fma_f(a, b, c, p, n))

#ifdef SPU_XFLOAT_SHADOW
static inline int spu__ap_isext(uint32_t w) { return (w & SPU__AP_EXP) == SPU__AP_EXP; }
static inline int spu__ap_iszero(uint32_t w) { return (w & SPU__AP_EXP) == 0; }
/* kind: 0 fa, 1 fs, 2 fm, 3 fma family; mul: the op multiplies a by b */
/* noinline: __builtin_return_address(0) is then an address inside the lifted function that did the op */
__attribute__((noinline)) static void spu__ap_tally(int kind, int mul, const u128* a, const u128* b, const u128* c,
                                                    const u128* exact, const u128* raw, const u128* approx)
{
    unsigned long long d[10] = { 0 };
    for (int i = 0; i < 4; i++) {
        const uint32_t e = exact->_u32[i], q = approx->_u32[i];
        d[0]++;
        if (e != q) {
            d[1]++;
            if (((e ^ q) & SPU__AP_SIGN) == 0) {
                const uint32_t m = (e & ~SPU__AP_SIGN) > (q & ~SPU__AP_SIGN) ? (e & ~SPU__AP_SIGN) - (q & ~SPU__AP_SIGN)
                                                                            : (q & ~SPU__AP_SIGN) - (e & ~SPU__AP_SIGN);
                d[2] += m;
                if (m > d[3]) d[3] = m;
            } else if (((e | q) & ~SPU__AP_SIGN) == 0) {
                d[8]++;                                        /* +0 vs -0 */
            } else {
                d[9]++;                                        /* opposite signs, not both zero */
            }
        }
        if (spu__ap_isext(e)) d[4]++;
        if (spu__ap_isext(a->_u32[i]) || spu__ap_isext(b->_u32[i]) || (c && spu__ap_isext(c->_u32[i]))) d[5]++;
        if (spu__ap_isext(raw->_u32[i])) d[6]++;
        if (mul && ((spu__ap_isext(a->_u32[i]) && spu__ap_iszero(b->_u32[i])) ||
                    (spu__ap_isext(b->_u32[i]) && spu__ap_iszero(a->_u32[i])))) d[7]++;
    }
    if (d[4]) spu__ap_note_site(__builtin_return_address(0), d[4]);
    for (int k = 0; k < 10; k++) {
        if (k == 3) {
            unsigned long long cur = __atomic_load_n(&g_spu_xfloat_shadow[kind][3], __ATOMIC_RELAXED);
            while (d[3] > cur && !__atomic_compare_exchange_n(&g_spu_xfloat_shadow[kind][3], &cur, d[3], 1,
                                                              __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
        } else if (d[k]) {
            __atomic_fetch_add(&g_spu_xfloat_shadow[kind][k], d[k], __ATOMIC_RELAXED);
        }
    }
}
#define SPU__AP_SHADOW2(kind, mul, exactexpr, rawf) do { const u128 _e = (exactexpr); const u128 _r = spu__ap_raw(rawf); \
    const u128 _q = spu__ap_out(rawf); spu__ap_tally(kind, mul, &a, &b, NULL, &_e, &_r, &_q); return _e; } while (0)
#define SPU__AP_SHADOW3(mul, exactexpr, rawf) do { const u128 _e = (exactexpr); const u128 _r = spu__ap_raw(rawf); \
    const u128 _q = spu__ap_out(rawf); spu__ap_tally(3, mul, &a, &b, &c, &_e, &_r, &_q); return _e; } while (0)
static inline u128 spu__sw_fa(u128 a, u128 b)  { SPU__AP_SHADOW2(0, 0, spu_fa(a, b), spu__ap_fa_f(a, b)); }
static inline u128 spu__sw_fs(u128 a, u128 b)  { SPU__AP_SHADOW2(1, 0, spu_fs(a, b), spu__ap_fs_f(a, b)); }
static inline u128 spu__sw_fm(u128 a, u128 b)  { SPU__AP_SHADOW2(2, 1, spu_fm(a, b), spu__ap_fm_f(a, b)); }
static inline u128 spu__sw_fma(u128 a, u128 b, u128 c)  { SPU__AP_SHADOW3(1, spu_fma(a, b, c), spu__ap_fma_f(a, b, c, 0, 0)); }
static inline u128 spu__sw_fms(u128 a, u128 b, u128 c)  { SPU__AP_SHADOW3(1, spu_fms(a, b, c), spu__ap_fma_f(a, b, c, 0, 1)); }
static inline u128 spu__sw_fnms(u128 a, u128 b, u128 c) { SPU__AP_SHADOW3(1, spu_fnms(a, b, c), spu__ap_fma_f(a, b, c, 1, 0)); }
#else
static inline u128 spu__sw_fa(u128 a, u128 b)  { return g_spu_xfloat_approx ? spu__ap_fa(a, b) : spu_fa(a, b); }
static inline u128 spu__sw_fs(u128 a, u128 b)  { return g_spu_xfloat_approx ? spu__ap_fs(a, b) : spu_fs(a, b); }
static inline u128 spu__sw_fm(u128 a, u128 b)  { return g_spu_xfloat_approx ? spu__ap_fm(a, b) : spu_fm(a, b); }
static inline u128 spu__sw_fma(u128 a, u128 b, u128 c)  { return g_spu_xfloat_approx ? spu__ap_fma(a, b, c, 0, 0) : spu_fma(a, b, c); }
static inline u128 spu__sw_fms(u128 a, u128 b, u128 c)  { return g_spu_xfloat_approx ? spu__ap_fma(a, b, c, 0, 1) : spu_fms(a, b, c); }
static inline u128 spu__sw_fnms(u128 a, u128 b, u128 c) { return g_spu_xfloat_approx ? spu__ap_fma(a, b, c, 1, 0) : spu_fnms(a, b, c); }
#endif
#define spu_fa(a, b)      spu__sw_fa(a, b)
#define spu_fs(a, b)      spu__sw_fs(a, b)
#define spu_fm(a, b)      spu__sw_fm(a, b)
#define spu_fma(a, b, c)  spu__sw_fma(a, b, c)
#define spu_fms(a, b, c)  spu__sw_fms(a, b, c)
#define spu_fnms(a, b, c) spu__sw_fnms(a, b, c)
#endif /* SPU_XFLOAT_APPROX_SWITCH */
