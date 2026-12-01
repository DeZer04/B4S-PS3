/* B4S research (research/spu-xfloat): SPU_XFLOAT_APPROX_SWITCH, a per-TU opt-in. In a TU built with it,
 * spu_fa/fs/fm/fma/fms/fnms check g_spu_xfloat_approx at run time and, when it is set, use the host's own
 * single-precision ops (round to nearest, not the SPU's truncation; Inf/NaN for the SPU's extended range)
 * with only the SPU's zero rules kept: an input with biased exponent 0 is +0 and a result with biased
 * exponent 0 is +0. That is about what RPCS3's default "SPU XFloat Accuracy: approximate" trades.
 * Off (0) the exact helpers above run unchanged. */
#ifdef SPU_XFLOAT_APPROX_SWITCH
#ifdef __cplusplus
extern "C" {
#endif
extern int g_spu_xfloat_approx;
#ifdef __cplusplus
}
#endif
#if defined(__ARM_NEON)
static inline float32x4_t spu__ap_in(const u128* v) {
    const uint32x4_t x = vld1q_u32(v->_u32);
    const uint32x4_t z = vceqq_u32(vandq_u32(x, vdupq_n_u32(0x7F800000u)), vdupq_n_u32(0));
    return vreinterpretq_f32_u32(vbicq_u32(x, z));
}
static inline u128 spu__ap_out(float32x4_t f) {
    const uint32x4_t x = vreinterpretq_u32_f32(f);
    const uint32x4_t z = vceqq_u32(vandq_u32(x, vdupq_n_u32(0x7F800000u)), vdupq_n_u32(0));
    u128 r; vst1q_u32(r._u32, vbicq_u32(x, z)); return r;
}
static inline u128 spu__ap_fa(u128 a, u128 b) { return spu__ap_out(vaddq_f32(spu__ap_in(&a), spu__ap_in(&b))); }
static inline u128 spu__ap_fs(u128 a, u128 b) { return spu__ap_out(vsubq_f32(spu__ap_in(&a), spu__ap_in(&b))); }
static inline u128 spu__ap_fm(u128 a, u128 b) { return spu__ap_out(vmulq_f32(spu__ap_in(&a), spu__ap_in(&b))); }
static inline u128 spu__ap_fma(u128 a, u128 b, u128 c, int negp, int negc) {
    float32x4_t x = spu__ap_in(&a), y = spu__ap_in(&b), z = spu__ap_in(&c);
    if (negp) x = vnegq_f32(x);
    if (negc) z = vnegq_f32(z);
    return spu__ap_out(vfmaq_f32(z, x, y));
}
#else
#include <smmintrin.h>
static inline __m128 spu__ap_in(const u128* v) {
    const __m128i x = _mm_loadu_si128((const __m128i*)v->_u32);
    const __m128i z = _mm_cmpeq_epi32(_mm_and_si128(x, _mm_set1_epi32(0x7F800000)), _mm_setzero_si128());
    return _mm_castsi128_ps(_mm_andnot_si128(z, x));
}
static inline u128 spu__ap_out(__m128 f) {
    const __m128i x = _mm_castps_si128(f);
    const __m128i z = _mm_cmpeq_epi32(_mm_and_si128(x, _mm_set1_epi32(0x7F800000)), _mm_setzero_si128());
    u128 r; _mm_storeu_si128((__m128i*)r._u32, _mm_andnot_si128(z, x)); return r;
}
static inline u128 spu__ap_fa(u128 a, u128 b) { return spu__ap_out(_mm_add_ps(spu__ap_in(&a), spu__ap_in(&b))); }
static inline u128 spu__ap_fs(u128 a, u128 b) { return spu__ap_out(_mm_sub_ps(spu__ap_in(&a), spu__ap_in(&b))); }
static inline u128 spu__ap_fm(u128 a, u128 b) { return spu__ap_out(_mm_mul_ps(spu__ap_in(&a), spu__ap_in(&b))); }
static inline u128 spu__ap_fma(u128 a, u128 b, u128 c, int negp, int negc) {
    __m128 p = _mm_mul_ps(spu__ap_in(&a), spu__ap_in(&b));          /* not fused: SSE4.1 has no FMA */
    __m128 z = spu__ap_in(&c);
    if (negp) p = _mm_xor_ps(p, _mm_set1_ps(-0.0f));
    if (negc) z = _mm_xor_ps(z, _mm_set1_ps(-0.0f));
    return spu__ap_out(_mm_add_ps(p, z));
}
#endif
static inline u128 spu__sw_fa(u128 a, u128 b)  { return g_spu_xfloat_approx ? spu__ap_fa(a, b) : spu_fa(a, b); }
static inline u128 spu__sw_fs(u128 a, u128 b)  { return g_spu_xfloat_approx ? spu__ap_fs(a, b) : spu_fs(a, b); }
static inline u128 spu__sw_fm(u128 a, u128 b)  { return g_spu_xfloat_approx ? spu__ap_fm(a, b) : spu_fm(a, b); }
static inline u128 spu__sw_fma(u128 a, u128 b, u128 c)  { return g_spu_xfloat_approx ? spu__ap_fma(a, b, c, 0, 0) : spu_fma(a, b, c); }
static inline u128 spu__sw_fms(u128 a, u128 b, u128 c)  { return g_spu_xfloat_approx ? spu__ap_fma(a, b, c, 0, 1) : spu_fms(a, b, c); }
static inline u128 spu__sw_fnms(u128 a, u128 b, u128 c) { return g_spu_xfloat_approx ? spu__ap_fma(a, b, c, 1, 0) : spu_fnms(a, b, c); }
#define spu_fa(a, b)      spu__sw_fa(a, b)
#define spu_fs(a, b)      spu__sw_fs(a, b)
#define spu_fm(a, b)      spu__sw_fm(a, b)
#define spu_fma(a, b, c)  spu__sw_fma(a, b, c)
#define spu_fms(a, b, c)  spu__sw_fms(a, b, c)
#define spu_fnms(a, b, c) spu__sw_fnms(a, b, c)
#endif /* SPU_XFLOAT_APPROX_SWITCH */
