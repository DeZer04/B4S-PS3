/* B4S research (research/spu-xfloat): the switch read by SPU code built with SPU_XFLOAT_APPROX_SWITCH
 * (spu_helpers.h). PS3RECOMP_SPU_XFLOAT_APPROX=1 sets it for the whole run; PS3RECOMP_SPU_XFLOAT_CTL=<file>
 * makes a thread re-read it from the file every 250 ms, for an in-run A/B. */
int g_spu_xfloat_approx;
#ifndef _WIN32
static void* spu_xfloat_ctl_thread(void* p)
{
    const char* path = (const char*)p;
    int last = -1;
    for (;;) {
        FILE* f = fopen(path, "r");
        int v;
        if (f) { if (fscanf(f, "%d", &v) == 1) { __atomic_store_n(&g_spu_xfloat_approx, v != 0, __ATOMIC_RELAXED);
                     if (v != last) { fprintf(stderr, "[spu_workload] SPU xfloat %s\n", v ? "APPROXIMATE" : "exact"); last = v; } }
                 fclose(f); }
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
