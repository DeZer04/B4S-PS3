
/* B4S research: PS3RECOMP_SPU_TASK_SLOTS=N (N > 0): at most N async SPU tasks run at once, on a few reused
 * workers (spu_task_slots.h). PS3RECOMP_SPU_TASK_SPIN_US (default 50), PS3RECOMP_SPU_TASK_STALL_MS
 * (default 4) and PS3RECOMP_SPU_TASK_STALL_MULT (default 4: the valve waits max(stall_ms, mult x mean
 * task time)), PS3RECOMP_SPU_TASK_CPUS (e.g. 4-7). Overrides PS3RECOMP_SPU_TASK_POOL.
 * PS3RECOMP_SPU_TASK_SLOTS_CTL=<file>: a side thread re-reads N from the file every 250 ms (0 = the task
 * pool), so one run can switch for an in-run A/B, and writes the scheduler's counters to <file>.stats. */
static spu_task_slots s_spu_slots = { .mu = PTHREAD_MUTEX_INITIALIZER };
__thread spu_slot_worker* spu_slots_self;
__thread spu_task_slots*  spu_slots_self_pool;
static __thread int s_slot_block_depth;
static int s_slots_want = -1;          /* N wanted (env, then the CTL thread); read lock-free */
static void* spu_task_slots_ctl_thread(void* p)
{
    const char* path = (const char*)p;
    char stats_path[1024], tmp_path[1040], line[512];
    snprintf(stats_path, sizeof stats_path, "%s.stats", path);
    snprintf(tmp_path, sizeof tmp_path, "%s.stats.tmp", path);
    for (;;) {
        FILE* f = fopen(path, "r");
        int m;
        if (f) { if (fscanf(f, "%d", &m) == 1) __atomic_store_n(&s_slots_want, m < 0 ? 0 : m, __ATOMIC_RELEASE); fclose(f); }
        if (s_spu_slots.inited) {
            spu_task_slots_stats(&s_spu_slots, line, sizeof line, 1);
            FILE* o = fopen(tmp_path, "w");
            if (o) { fputs(line, o); fclose(o); rename(tmp_path, stats_path); }
        }
        const struct timespec ts = { 0, 250000000L };
        nanosleep(&ts, NULL);
    }
    return NULL;
}
static int spu_task_slots_enabled(void)
{
    static int configured;
    static int on;                     /* last mode announced */
    if (!__atomic_load_n(&configured, __ATOMIC_ACQUIRE)) {
        pthread_mutex_lock(&s_spu_slots.mu);
        if (!configured) {
            const char* e  = ps3_env_once("PS3RECOMP_SPU_TASK_SLOTS");
            const char* sp = ps3_env_once("PS3RECOMP_SPU_TASK_SPIN_US");
            const char* st = ps3_env_once("PS3RECOMP_SPU_TASK_STALL_MS");
            const char* sm = ps3_env_once("PS3RECOMP_SPU_TASK_STALL_MULT");
            const char* ctl = ps3_env_once("PS3RECOMP_SPU_TASK_SLOTS_CTL");
            const int n = e ? atoi(e) : 0;
            s_spu_slots.slots = n > 0 ? (unsigned)n : 1u;
            s_spu_slots.spin_us = sp ? (unsigned)atoi(sp) : 50u;
            s_spu_slots.stall_ms = st ? (unsigned)atoi(st) : 4u;
            s_spu_slots.stall_mult = sm ? (unsigned)atoi(sm) : 4u;
            s_spu_slots.idle_ms = 2000u;
            s_spu_slots.stack_size = (size_t)256u << 20;
            spu_slots_parse_cpus(&s_spu_slots, ps3_env_once("PS3RECOMP_SPU_TASK_CPUS"));
            __atomic_store_n(&s_slots_want, n > 0 ? n : 0, __ATOMIC_RELEASE);
            if (ctl && *ctl) { pthread_t th; if (pthread_create(&th, NULL, spu_task_slots_ctl_thread, (void*)ctl) == 0) pthread_detach(th); }
            __atomic_store_n(&configured, 1, __ATOMIC_RELEASE);
        }
        pthread_mutex_unlock(&s_spu_slots.mu);
        spu_task_slots_init(&s_spu_slots, s_spu_slots.slots);
    }
    const int want = __atomic_load_n(&s_slots_want, __ATOMIC_ACQUIRE);
    if (want > 0 && (unsigned)want != __atomic_load_n(&s_spu_slots.slots, __ATOMIC_RELAXED)) {
        pthread_mutex_lock(&s_spu_slots.mu);
        s_spu_slots.slots = (unsigned)want;
        pthread_mutex_unlock(&s_spu_slots.mu);
    }
    if ((want > 0) != on || want < 0) {
        on = want > 0;
        fprintf(stderr, "[spu_workload] SPU task slots: %d (spin %u us, stall %u ms / x%u mean task, cpus %s)%s\n",
                want > 0 ? want : 0, s_spu_slots.spin_us, s_spu_slots.stall_ms, s_spu_slots.stall_mult,
                s_spu_slots.have_cpus ? "pinned" : "any", want > 0 ? "" : " -> off: the task pool runs new tasks");
    }
    return want > 0;
}
/* A task about to block in the OS gives its run slot to a queued task (nesting-safe). */
void spu_task_slots_block_begin(void)
{
    if (spu_slots_self_pool && s_slot_block_depth++ == 0) spu_task_slots_block_begin_on(spu_slots_self_pool);
}
void spu_task_slots_block_end(void)
{
    if (spu_slots_self_pool && --s_slot_block_depth == 0) spu_task_slots_block_end_on(spu_slots_self_pool);
}
