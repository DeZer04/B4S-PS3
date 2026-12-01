/* B4S research: synthetic tests of the bounded SPU task scheduler (runtime/spu/spu_task_slots.h).
 *
 *   cc -O2 -pthread test_spu_task_slots.c -o t && ./t        (also with -fsanitize=thread)
 *
 *  1. poll_valve: every slot is taken by a task that polls a flag only a queued task sets. Only the
 *     stall valve can start the setter: it must finish, with overflow >= 1 and latency ~ the threshold.
 *  2. poll_chain: more pollers than slots, the setter queued last: one task per stall period gets out,
 *     so the latency is ~ (pollers + 1 - slots) x the threshold.
 *  3. block_frees: the same shape, but the waiters block through spu_task_slots_block_begin_on/end_on
 *     (the path a channel wait or WAIT_SIGNAL takes): the setter must start at once, overflow == 0.
 *  4. resize: the slot count is raised while tasks are queued; every task runs once.
 *  5. stress: 20000 tasks of random length from 4 submitting threads; every task runs exactly once, and
 *     the number running at once never exceeds slots + overflow.
 * Exit code 0 = all passed. */
#define _GNU_SOURCE   /* sched_setaffinity, pthread_setname_np (the runtime builds with -D_GNU_SOURCE) */
#include "../spu_task_slots.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

__thread spu_slot_worker* spu_slots_self;
__thread spu_task_slots*  spu_slots_self_pool;

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { g_fail = 1; printf("  FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static uint64_t now_ns(void) { return spu_slots_now_ns(); }
static void sleep_us(unsigned us) { struct timespec t = { 0, (long)us * 1000L }; nanosleep(&t, NULL); }

/* Heap and never freed: the monitor and idle workers keep a pointer to it after a test ends. */
static spu_task_slots* slots_new(unsigned n, unsigned stall_ms)
{
    spu_task_slots* s = (spu_task_slots*)calloc(1, sizeof *s);
    pthread_mutex_init(&s->mu, NULL);
    s->slots = n; s->stall_ms = stall_ms; s->stall_mult = 4; s->spin_us = 20; s->idle_ms = 200;
    spu_task_slots_init(s, n);
    return s;
}

static void wait_idle(spu_task_slots* s)
{
    for (;;) {
        pthread_mutex_lock(&s->mu);
        const int busy = s->running || s->head;
        pthread_mutex_unlock(&s->mu);
        if (!busy) return;
        sleep_us(200);
    }
}

/* ---- 1/2: pollers and a setter ------------------------------------------------------------------ */
typedef struct { spu_slot_item item; atomic_int* flag; int setter; atomic_int* done; } poll_task;
static void poll_run(void* p)
{
    poll_task* t = (poll_task*)p;
    if (t->setter) atomic_store(t->flag, 1);
    else while (!atomic_load(t->flag)) spu_slots_relax();   /* holds its slot: a GETLLAR-style wait */
    atomic_fetch_add(t->done, 1);
}

static void test_poll(const char* name, unsigned slots, unsigned pollers)
{
    spu_task_slots* s = slots_new(slots, 4);
    atomic_int flag = 0, done = 0;
    poll_task* t = (poll_task*)calloc(pollers + 1, sizeof *t);
    const uint64_t t0 = now_ns();
    for (unsigned i = 0; i <= pollers; i++) {
        t[i].flag = &flag; t[i].done = &done; t[i].setter = (i == pollers);
        spu_task_slots_submit(s, &t[i].item, poll_run, &t[i]);
    }
    while (atomic_load(&done) < (int)pollers + 1 && now_ns() - t0 < 5000000000ull) sleep_us(100);
    const double ms = (now_ns() - t0) / 1e6;
    wait_idle(s);
    const unsigned expect = pollers + 1 > slots ? pollers + 1 - slots : 0;
    printf("%s: slots %u pollers %u: done %d in %.1f ms, overflow %llu (expect >= %u), blocks %llu\n", name, slots,
           pollers, atomic_load(&done), ms, s->overflow, expect, s->blocks);
    CHECK(atomic_load(&done) == (int)pollers + 1, "%s did not finish", name);
    CHECK(s->overflow >= expect, "%s: overflow %llu < %u", name, s->overflow, expect);
    CHECK(ms >= expect * 4.0 * 0.8 && ms < expect * 4.0 * 3 + 50, "%s: latency %.1f ms vs %u x 4 ms", name, ms, expect);
    free(t);
}

/* ---- 3: waiters that block (free their slot) ------------------------------------------------- */
typedef struct { spu_slot_item item; spu_task_slots* s; pthread_mutex_t* m; pthread_cond_t* cv; int* flag;
                 int setter; atomic_int* done; uint64_t* set_ns; } block_task;
static void block_run(void* p)
{
    block_task* t = (block_task*)p;
    if (t->setter) {
        pthread_mutex_lock(t->m); *t->flag = 1; *t->set_ns = now_ns(); pthread_cond_broadcast(t->cv); pthread_mutex_unlock(t->m);
    } else {
        spu_task_slots_block_begin_on(t->s);           /* as spu_ch_wait / WAIT_SIGNAL do */
        pthread_mutex_lock(t->m);
        while (!*t->flag) pthread_cond_wait(t->cv, t->m);
        pthread_mutex_unlock(t->m);
        spu_task_slots_block_end_on(t->s);
    }
    atomic_fetch_add(t->done, 1);
}

static void test_block(unsigned slots, unsigned waiters)
{
    spu_task_slots* s = slots_new(slots, 4);
    pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER; pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
    int flag = 0; atomic_int done = 0; uint64_t set_ns = 0;
    block_task* t = (block_task*)calloc(waiters + 1, sizeof *t);
    const uint64_t t0 = now_ns();
    for (unsigned i = 0; i <= waiters; i++) {
        t[i].s = s; t[i].m = &m; t[i].cv = &cv; t[i].flag = &flag; t[i].done = &done; t[i].set_ns = &set_ns;
        t[i].setter = (i == waiters);
        spu_task_slots_submit(s, &t[i].item, block_run, &t[i]);
    }
    while (atomic_load(&done) < (int)waiters + 1 && now_ns() - t0 < 5000000000ull) sleep_us(100);
    wait_idle(s);
    const double ms = set_ns ? (set_ns - t0) / 1e6 : -1;
    printf("block_frees: slots %u waiters %u: done %d, setter ran after %.2f ms, overflow %llu, blocks %llu\n",
           slots, waiters, atomic_load(&done), ms, s->overflow, s->blocks);
    CHECK(atomic_load(&done) == (int)waiters + 1, "block_frees did not finish");
    CHECK(s->overflow == 0, "block_frees needed the valve (overflow %llu)", s->overflow);
    CHECK(s->blocks == waiters, "blocks %llu != %u", s->blocks, waiters);
    /* what matters is that no valve was needed (overflow == 0 above); the latency only has to be far below the
     * 4 ms valve on a real host, and qemu-user or a loaded host is slower, so this bound is loose */
    CHECK(ms >= 0 && ms < 50.0, "setter started late: %.2f ms", ms);
    free(t);
}

/* ---- 4/5: counting ---------------------------------------------------------------------------- */
static atomic_int g_running, g_max_running;
typedef struct { spu_slot_item item; atomic_int* count; unsigned us; } count_task;
static void count_run(void* p)
{
    count_task* t = (count_task*)p;
    const int r = atomic_fetch_add(&g_running, 1) + 1;
    int m = atomic_load(&g_max_running);
    while (r > m && !atomic_compare_exchange_weak(&g_max_running, &m, r)) {}
    if (t->us) sleep_us(t->us);
    atomic_fetch_add(t->count, 1);
    atomic_fetch_sub(&g_running, 1);
}

static void test_resize(void)
{
    spu_task_slots* s = slots_new(1, 50);
    enum { N = 40 };
    atomic_int count[N]; count_task t[N];
    const uint64_t t0 = now_ns();
    for (int i = 0; i < N; i++) { atomic_init(&count[i], 0); t[i].count = &count[i]; t[i].us = 1000; spu_task_slots_submit(s, &t[i].item, count_run, &t[i]); }
    sleep_us(5000);
    pthread_mutex_lock(&s->mu); s->slots = 4; pthread_mutex_unlock(&s->mu);
    wait_idle(s);
    int bad = 0; for (int i = 0; i < N; i++) bad += atomic_load(&count[i]) != 1;
    printf("resize: 1 -> 4 slots with %d queued: %.1f ms (serial ~%d ms), bad %d\n", N, (now_ns() - t0) / 1e6, N, bad);
    CHECK(bad == 0, "resize: %d tasks did not run exactly once", bad);
    CHECK((now_ns() - t0) / 1e6 < N * 0.8, "resize did not speed up");
}

#define STRESS_N 20000
static spu_task_slots* g_ss;
static atomic_int g_scount[STRESS_N];
static count_task g_st[STRESS_N];
static void* stress_submitter(void* p)
{
    const int k = (int)(intptr_t)p;
    unsigned seed = 1234u + (unsigned)k;
    for (int i = k; i < STRESS_N; i += 4) {
        g_st[i].count = &g_scount[i];
        g_st[i].us = (unsigned)(rand_r(&seed) % 200u);
        spu_task_slots_submit(g_ss, &g_st[i].item, count_run, &g_st[i]);
        if ((i & 63) == 0) sleep_us(rand_r(&seed) % 300u);
    }
    return NULL;
}
static void test_stress(void)
{
    g_ss = slots_new(4, 4);
    atomic_store(&g_max_running, 0);
    pthread_t th[4];
    const uint64_t t0 = now_ns();
    for (int k = 0; k < 4; k++) pthread_create(&th[k], NULL, stress_submitter, (void*)(intptr_t)k);
    for (int k = 0; k < 4; k++) pthread_join(th[k], NULL);
    wait_idle(g_ss);
    int bad = 0; for (int i = 0; i < STRESS_N; i++) bad += atomic_load(&g_scount[i]) != 1;
    pthread_mutex_lock(&g_ss->mu);   /* idle workers retire (threads--) under it */
    printf("stress: %d tasks in %.0f ms, max running %d (slots 4 + overflow %llu), direct %llu queued %llu, "
           "threads %u created %llu, bad %d\n", STRESS_N, (now_ns() - t0) / 1e6, atomic_load(&g_max_running),
           g_ss->overflow, g_ss->direct, g_ss->queued_total, g_ss->threads, g_ss->created, bad);
    const unsigned long long ovf = g_ss->overflow;
    pthread_mutex_unlock(&g_ss->mu);
    CHECK(bad == 0, "stress: %d tasks did not run exactly once", bad);
    CHECK(atomic_load(&g_max_running) <= 4 + (int)ovf, "stress: more running than slots + overflow");
}

int main(void)
{
    test_poll("poll_valve", 2, 2);
    test_poll("poll_chain", 2, 4);
    test_block(2, 2);
    test_block(2, 5);
    test_resize();
    test_stress();
    printf(g_fail ? "FAILED\n" : "all passed\n");
    return g_fail;
}
