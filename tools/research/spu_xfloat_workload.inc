/* B4S research (research/spu-xfloat): the switch read by SPU code built with SPU_XFLOAT_APPROX_SWITCH
 * (spu_helpers.h). PS3RECOMP_SPU_XFLOAT_APPROX=1 sets it for the whole run; PS3RECOMP_SPU_XFLOAT_CTL=<file>
 * makes a thread re-read it from the file every 250 ms, for an in-run A/B, and write the shadow counters
 * (SPU code built with SPU_XFLOAT_SHADOW) and the sites that produced extended-range results to <file>.stats. */
int g_spu_xfloat_approx;
unsigned long long g_spu_xfloat_shadow[4][10];
#define SPU_XF_SITES 32
static void* s_xf_site[SPU_XF_SITES];
static unsigned long long s_xf_site_n[SPU_XF_SITES];
void spu__ap_note_site(void* ret, unsigned long long n)
{
    for (int i = 0; i < SPU_XF_SITES; i++) {
        void* cur = __atomic_load_n(&s_xf_site[i], __ATOMIC_ACQUIRE);
        if (cur == ret) { __atomic_fetch_add(&s_xf_site_n[i], n, __ATOMIC_RELAXED); return; }
        if (!cur) {
            void* expect = NULL;
            if (__atomic_compare_exchange_n(&s_xf_site[i], &expect, ret, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) || expect == ret) {
                __atomic_fetch_add(&s_xf_site_n[i], n, __ATOMIC_RELAXED);
                return;
            }
        }
    }
}
#ifndef _WIN32
#include <dlfcn.h>
static void* spu_xfloat_ctl_thread(void* p)
{
    const char* path = (const char*)p;
    char stats_path[1024], tmp_path[1040];
    snprintf(stats_path, sizeof stats_path, "%s.stats", path);
    snprintf(tmp_path, sizeof tmp_path, "%s.stats.tmp", path);
    static const char* kind[4] = { "fa", "fs", "fm", "fma" };
    int last = -1;
    for (;;) {
        FILE* f = fopen(path, "r");
        int v;
        if (f) { if (fscanf(f, "%d", &v) == 1) { __atomic_store_n(&g_spu_xfloat_approx, v != 0, __ATOMIC_RELAXED);
                     if (v != last) { fprintf(stderr, "[spu_workload] SPU xfloat %s\n", v ? "APPROXIMATE" : "exact"); last = v; } }
                 fclose(f); }
        FILE* o = fopen(tmp_path, "w");
        if (o) {
            for (int k = 0; k < 4; k++) {
                unsigned long long c[10];
                for (int j = 0; j < 10; j++) c[j] = __atomic_load_n(&g_spu_xfloat_shadow[k][j], __ATOMIC_RELAXED);
                fprintf(o, "%s lanes=%llu differ=%llu ulp_sum=%llu ulp_max=%llu exact_ext=%llu in_ext=%llu "
                           "approx_nonfinite_raw=%llu inf_times_zero=%llu signed_zero=%llu opposite_sign=%llu\n", kind[k],
                        c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7], c[8], c[9]);
            }
            for (int i = 0; i < SPU_XF_SITES; i++) {
                void* a = __atomic_load_n(&s_xf_site[i], __ATOMIC_ACQUIRE);
                if (!a) break;
                Dl_info di;
                const int ok = dladdr(a, &di);
                fprintf(o, "site %s+0x%lx count=%llu addr=%p\n", ok && di.dli_sname ? di.dli_sname : "?",
                        ok && di.dli_saddr ? (unsigned long)((char*)a - (char*)di.dli_saddr) : 0ul,
                        __atomic_load_n(&s_xf_site_n[i], __ATOMIC_RELAXED), a);
            }
            fclose(o);
            rename(tmp_path, stats_path);
        }
        const struct timespec ts = { 0, 250000000L };
        nanosleep(&ts, NULL);
    }
    return NULL;
}
__attribute__((constructor)) static void spu_xfloat_init(void)
{
    const char* e = getenv("PS3RECOMP_SPU_XFLOAT_APPROX");
    g_spu_xfloat_approx = e && e[0] == '1';
    const char* ctl = getenv("PS3RECOMP_SPU_XFLOAT_CTL");
    if (ctl && *ctl) { pthread_t th; if (pthread_create(&th, NULL, spu_xfloat_ctl_thread, (void*)ctl) == 0) pthread_detach(th); }
}
#endif
