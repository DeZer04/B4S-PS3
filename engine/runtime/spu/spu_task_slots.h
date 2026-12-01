/*
 * ps3recomp (B4S research) - a bounded SPU task scheduler: N run slots, like N SPUs (POSIX)
 *
 * spu_task_pool.h starts every async SPU task at once on a host thread of its own, so a frame that creates
 * ~40 SPURS tasks in a burst runs ~40 host threads at once. On an 8-core big.LITTLE phone that is 40
 * runnable threads, each running one task per frame on a cold core, plus a futex hand-off per task.
 *
 * Here at most `slots` tasks run at once, as on a PS3, where SPURS runs at most one task per SPU and a
 * task that waits for a signal is swapped out:
 *  - submit: a free slot starts the task now, on the most recently idled worker (LIFO, so a few workers
 *    stay hot and look busy to the host scheduler), else on a new worker; with no free slot it is queued.
 *  - A worker that finishes a task takes the next queued one itself (no hand-off) before going idle.
 *  - A task that blocks (a channel wait, WAIT_SIGNAL) gives its slot up for the wait
 *    (spu_task_slots_block_begin/end), so a queued task that would satisfy the wait can run.
 *  - Progress guarantee: a task may also wait by polling memory, which does not give its slot up. If
 *    tasks are queued and no task has finished or blocked for `stall_ms`, a monitor starts one queued
 *    task beyond the limit. So "a task that waits for another can never be queued behind it forever"
 *    still holds; it can only be delayed by stall_ms.
 *  - An idle worker spins up to `spin_us` for new work before it sleeps on its own condvar (a targeted
 *    wake, no broadcast), and exits after idle_ms without work.
 *  - Optional CPU affinity for the workers (e.g. the big cores).
 *
 * Header-only, POSIX only. The caller owns the item memory, as with spu_task_pool.h.
 */
#ifndef PS3RECOMP_SPU_TASK_SLOTS_H
#define PS3RECOMP_SPU_TASK_SLOTS_H

#if !defined(_WIN32)
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(__linux__) || defined(__ANDROID__)
#include <sys/syscall.h>
#include <unistd.h>
#endif

typedef struct spu_slot_item {
    void (*run)(void* arg);
    void* arg;
    struct spu_slot_item* next;
} spu_slot_item;

typedef struct spu_slot_worker {
    pthread_cond_t cv;
    spu_slot_item* job;              /* assigned, not yet started (written under mu, read by a spinner) */
    struct spu_slot_worker* next_idle;
    int sleeping;                    /* in pthread_cond_timedwait: the giver must signal */
    int id;
} spu_slot_worker;

typedef struct spu_task_slots {
    pthread_mutex_t mu;
    pthread_cond_t  mon_cv;
    spu_slot_item*  head;
    spu_slot_item*  tail;
    unsigned queued;
    unsigned running;                /* tasks holding a slot (can exceed slots by the monitor's overflow) */
    unsigned slots;
    unsigned threads;
    spu_slot_worker* idle_top;       /* LIFO */
    uint64_t last_progress_ns;       /* a task finished or blocked */
    unsigned idle_ms, spin_us, stall_ms;
    size_t   stack_size;
    int      mon_started;
    unsigned long long tasks, direct, queued_total, overflow, blocks, created, spins_hit;
    unsigned char cpus[1024 / 8];    /* affinity mask; all zero = none */
    int      have_cpus;
} spu_task_slots;

static inline uint64_t spu_slots_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static inline void spu_slots_relax(void)
{
#if defined(__aarch64__)
    __asm__ __volatile__("yield" ::: "memory");
#elif defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#endif
}

/* "4-7" or "0,2,4,6" */
static inline void spu_slots_parse_cpus(spu_task_slots* s, const char* list)
{
    memset(s->cpus, 0, sizeof s->cpus);
    s->have_cpus = 0;
    if (!list || !*list) return;
    const char* p = list;
    while (*p) {
        char* e;
        long a = strtol(p, &e, 10);
        if (e == p) break;
        long b = a;
        if (*e == '-') { p = e + 1; b = strtol(p, &e, 10); }
        for (long c = a; c <= b && c >= 0 && c < 1024; c++) { s->cpus[c / 8] |= (unsigned char)(1u << (c % 8)); s->have_cpus = 1; }
        p = (*e == ',') ? e + 1 : e;
        if (e == p && *p) break;
    }
}

static inline void spu_slots_pin_self(spu_task_slots* s)
{
#if defined(__linux__) || defined(__ANDROID__)
    if (!s->have_cpus) return;
    cpu_set_t set;
    CPU_ZERO(&set);
    for (int c = 0; c < 1024 && c < CPU_SETSIZE; c++)
        if (s->cpus[c / 8] & (1u << (c % 8))) CPU_SET(c, &set);
    sched_setaffinity((pid_t)syscall(SYS_gettid), sizeof set, &set);
#else
    (void)s;
#endif
}

/* The worker the current thread is, if it is one (for block_begin/end). */
extern __thread spu_slot_worker* spu_slots_self;
extern __thread spu_task_slots*  spu_slots_self_pool;

static inline void spu_slots_enqueue(spu_task_slots* s, spu_slot_item* it)
{
    it->next = NULL;
    if (s->tail) s->tail->next = it; else s->head = it;
    s->tail = it;
    s->queued++;
    s->queued_total++;
}

static inline spu_slot_item* spu_slots_dequeue(spu_task_slots* s)
{
    spu_slot_item* it = s->head;
    if (it) { s->head = it->next; if (!s->head) s->tail = NULL; s->queued--; }
    return it;
}

static void* spu_slots_worker_main(void* p);

typedef struct { spu_task_slots* s; spu_slot_item* first; int id; } spu_slots_start;

/* Start `it` on an idle worker or a new one. Caller holds mu and has counted the slot in `running`. */
static inline int spu_slots_give(spu_task_slots* s, spu_slot_item* it)
{
    spu_slot_worker* w = s->idle_top;
    if (w) {
        s->idle_top = w->next_idle;
        w->next_idle = NULL;
        __atomic_store_n(&w->job, it, __ATOMIC_RELEASE);
        if (w->sleeping) pthread_cond_signal(&w->cv); else s->spins_hit++;
        return 1;
    }
    spu_slots_start* st = (spu_slots_start*)malloc(sizeof *st);
    if (!st) return 0;
    st->s = s; st->first = it; st->id = (int)s->created;
    s->threads++;
    s->created++;
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    if (s->stack_size) pthread_attr_setstacksize(&attr, s->stack_size);
    int rc = pthread_create(&th, &attr, spu_slots_worker_main, st);
    pthread_attr_destroy(&attr);
    if (rc != 0) rc = pthread_create(&th, NULL, spu_slots_worker_main, st);
    if (rc != 0) { s->threads--; s->created--; free(st); return 0; }
    pthread_detach(th);
    return 1;
}

static void* spu_slots_monitor(void* p)
{
    spu_task_slots* s = (spu_task_slots*)p;
#if defined(__linux__) || defined(__ANDROID__)
    pthread_setname_np(pthread_self(), "spuslots-mon");
#endif
    pthread_mutex_lock(&s->mu);
    for (;;) {
        struct timespec until;
        clock_gettime(CLOCK_REALTIME, &until);
        long add_ns = s->head ? 1000000L : 200000000L;   /* 1 ms while work is queued, else 200 ms */
        until.tv_nsec += add_ns;
        if (until.tv_nsec >= 1000000000L) { until.tv_sec++; until.tv_nsec -= 1000000000L; }
        pthread_cond_timedwait(&s->mon_cv, &s->mu, &until);
        if (s->head && spu_slots_now_ns() - s->last_progress_ns >= (uint64_t)s->stall_ms * 1000000ull) {
            spu_slot_item* it = spu_slots_dequeue(s);
            s->running++;
            s->overflow++;
            s->last_progress_ns = spu_slots_now_ns();   /* one extra per stall period */
            if (!spu_slots_give(s, it)) { s->running--; spu_slots_enqueue(s, it); s->queued_total--; }
        }
    }
    return NULL;
}

static void* spu_slots_worker_main(void* p)
{
    spu_slots_start st = *(spu_slots_start*)p;
    free(p);
    spu_task_slots* s = st.s;
    spu_slot_worker self;
    memset(&self, 0, sizeof self);
    pthread_cond_init(&self.cv, NULL);
    self.id = st.id;
    spu_slots_self = &self;
    spu_slots_self_pool = s;
#if defined(__linux__) || defined(__ANDROID__)
    { char nm[16]; snprintf(nm, sizeof nm, "spuslot%d", st.id); pthread_setname_np(pthread_self(), nm); }
#endif
    spu_slots_pin_self(s);
    spu_slot_item* it = st.first;
    for (;;) {
        it->run(it->arg);          /* the run function may free the record `it` lives in */
        pthread_mutex_lock(&s->mu);
        s->last_progress_ns = spu_slots_now_ns();
        s->running--;
        if (s->head && s->running < s->slots) {   /* keep the slot: take the next task here */
            s->running++;
            it = spu_slots_dequeue(s);
            pthread_mutex_unlock(&s->mu);
            continue;
        }
        /* idle: push on the LIFO stack, spin, then sleep */
        self.job = NULL;
        self.next_idle = s->idle_top;
        s->idle_top = &self;
        pthread_mutex_unlock(&s->mu);
        it = NULL;
        if (s->spin_us) {
            const uint64_t until = spu_slots_now_ns() + (uint64_t)s->spin_us * 1000ull;
            unsigned k = 0;
            while (!(it = __atomic_load_n(&self.job, __ATOMIC_ACQUIRE))) {
                spu_slots_relax();
                if ((++k & 63) == 0 && spu_slots_now_ns() >= until) break;
            }
            if (it) continue;
        }
        pthread_mutex_lock(&s->mu);
        struct timespec until;
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_sec  += (time_t)(s->idle_ms / 1000u);
        until.tv_nsec += (long)(s->idle_ms % 1000u) * 1000000L;
        if (until.tv_nsec >= 1000000000L) { until.tv_sec++; until.tv_nsec -= 1000000000L; }
        int timed_out = 0;
        self.sleeping = 1;
        while (!(it = self.job) && !timed_out)
            timed_out = pthread_cond_timedwait(&self.cv, &s->mu, &until) == ETIMEDOUT;
        self.sleeping = 0;
        if (!it) {
            /* retire: unlink from the idle stack (it is still on it: nobody gave it a job) */
            spu_slot_worker** pp = &s->idle_top;
            while (*pp && *pp != &self) pp = &(*pp)->next_idle;
            if (*pp) *pp = self.next_idle;
            s->threads--;
            pthread_mutex_unlock(&s->mu);
            pthread_cond_destroy(&self.cv);
            return NULL;
        }
        pthread_mutex_unlock(&s->mu);
    }
}

/* Run `run(arg)` in a slot: now if one is free, else when one frees up. 1 on success. */
static inline int spu_task_slots_submit(spu_task_slots* s, spu_slot_item* it, void (*run)(void*), void* arg)
{
    it->run = run; it->arg = arg; it->next = NULL;
    pthread_mutex_lock(&s->mu);
    if (!s->mon_started) {
        s->mon_started = 1;
        s->last_progress_ns = spu_slots_now_ns();
        pthread_t th;
        if (pthread_create(&th, NULL, spu_slots_monitor, s) == 0) pthread_detach(th);
    }
    s->tasks++;
    int ok = 1;
    if (s->running < s->slots) {
        s->running++;
        s->direct++;
        if (!spu_slots_give(s, it)) { s->running--; ok = 0; }
    } else {
        if (!s->head) s->last_progress_ns = spu_slots_now_ns();   /* the stall clock starts when work starts waiting */
        spu_slots_enqueue(s, it);
        pthread_cond_signal(&s->mon_cv);
    }
    pthread_mutex_unlock(&s->mu);
    return ok;
}

/* Called by a task about to block (a channel wait, WAIT_SIGNAL): its slot goes to a queued task. */
static inline void spu_task_slots_block_begin_on(spu_task_slots* s)
{
    pthread_mutex_lock(&s->mu);
    s->blocks++;
    s->last_progress_ns = spu_slots_now_ns();
    s->running--;
    if (s->head && s->running < s->slots) {
        spu_slot_item* it = spu_slots_dequeue(s);
        s->running++;
        if (!spu_slots_give(s, it)) { s->running--; spu_slots_enqueue(s, it); s->queued_total--; }
    }
    pthread_mutex_unlock(&s->mu);
}

/* ... and back from it: it runs again at once (possibly above the limit until a task ends). */
static inline void spu_task_slots_block_end_on(spu_task_slots* s)
{
    pthread_mutex_lock(&s->mu);
    s->running++;
    pthread_mutex_unlock(&s->mu);
}
#endif /* !_WIN32 */

#endif /* PS3RECOMP_SPU_TASK_SLOTS_H */
