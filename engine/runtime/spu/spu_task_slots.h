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
 *    (spu_task_slots_block_begin_on/end_on), so a queued task that would satisfy the wait can run.
 *  - Progress guarantee: a task may also wait by polling memory, which does not give its slot up. If
 *    tasks are queued and no task has finished or blocked for the stall threshold, a monitor starts one
 *    queued task beyond the limit. The threshold is max(stall_ms, stall_mult x the mean task run time),
 *    so a slower host (longer tasks) does not trip it by being slow. The monitor sleeps until the
 *    threshold could next be reached, not on a fixed tick, and not at all while nothing is queued.
 *  - An idle worker spins up to `spin_us` for new work before it sleeps on its own condvar (a targeted
 *    wake, no broadcast), and exits after idle_ms without work. Timed waits use CLOCK_MONOTONIC.
 *  - Optional CPU affinity for the workers (e.g. the big cores).
 *
 * Header-only, POSIX only. The caller owns the item memory, as with spu_task_pool.h.
 * tests/test_spu_task_slots.c drives it directly.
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
    uint64_t enq_ns;                 /* when it was queued (for the queue-wait counters) */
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
    pthread_cond_t  mon_cv;          /* CLOCK_MONOTONIC (spu_task_slots_init) */
    int      inited;
    spu_slot_item*  head;
    spu_slot_item*  tail;
    unsigned queued;
    unsigned running;                /* tasks holding a slot (can exceed slots by the monitor's overflow) */
    unsigned slots;
    unsigned threads;
    spu_slot_worker* idle_top;       /* LIFO */
    uint64_t last_progress_ns;       /* a task finished or blocked */
    uint64_t task_ns_avg;            /* EWMA of task run time (1/8 weight), for the stall threshold */
    unsigned idle_ms, spin_us, stall_ms, stall_mult;
    size_t   stack_size;
    int      mon_started;
    /* counters (under mu) */
    unsigned long long tasks, direct, queued_total, overflow, blocks, created, spins_hit;
    unsigned long long qwait_ns_total, qwait_ns_max;   /* queue wait of dequeued tasks; max since reset */
    unsigned long long qwait_hist[8];  /* queue waits < 1, 2, 4, 8, 16, 32, 64 ms and >= 64 ms (cumulative) */
    unsigned char cpus[1024 / 8];    /* affinity mask; all zero = none */
    int      have_cpus;
} spu_task_slots;

static inline uint64_t spu_slots_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static inline struct timespec spu_slots_abs(uint64_t ns)
{
    struct timespec t;
    t.tv_sec = (time_t)(ns / 1000000000ull);
    t.tv_nsec = (long)(ns % 1000000000ull);
    return t;
}

static inline void spu_slots_cond_init(pthread_cond_t* cv)
{
    pthread_condattr_t a;
    pthread_condattr_init(&a);
#if !defined(__APPLE__)
    pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
#endif
    pthread_cond_init(cv, &a);
    pthread_condattr_destroy(&a);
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

/* The worker the current thread is, if it is one (for block_begin/end). Defined by the user of this header. */
extern __thread spu_slot_worker* spu_slots_self;
extern __thread spu_task_slots*  spu_slots_self_pool;

/* Defaults; call before the first submit (or let the first submit do it). Caller holds no lock. */
static inline void spu_task_slots_init(spu_task_slots* s, unsigned slots)
{
    pthread_mutex_lock(&s->mu);
    if (!s->inited) {
        spu_slots_cond_init(&s->mon_cv);
        if (!s->slots) s->slots = slots ? slots : 1u;
        if (!s->idle_ms) s->idle_ms = 2000u;
        if (!s->stall_ms) s->stall_ms = 4u;
        if (!s->stall_mult) s->stall_mult = 4u;
        s->inited = 1;
    }
    pthread_mutex_unlock(&s->mu);
}

/* The stall threshold: max(stall_ms, stall_mult x mean task time). Caller holds mu. */
static inline uint64_t spu_slots_stall_ns(const spu_task_slots* s)
{
    const uint64_t a = (uint64_t)s->stall_ms * 1000000ull, b = (uint64_t)s->stall_mult * s->task_ns_avg;
    return a > b ? a : b;
}

static inline void spu_slots_enqueue(spu_task_slots* s, spu_slot_item* it)
{
    it->next = NULL;
    it->enq_ns = spu_slots_now_ns();
    if (s->tail) s->tail->next = it; else s->head = it;
    s->tail = it;
    s->queued++;
    s->queued_total++;
}

static inline spu_slot_item* spu_slots_dequeue(spu_task_slots* s)
{
    spu_slot_item* it = s->head;
    if (it) {
        s->head = it->next;
        if (!s->head) s->tail = NULL;
        s->queued--;
        const uint64_t w = spu_slots_now_ns() - it->enq_ns;
        s->qwait_ns_total += w;
        if (w > s->qwait_ns_max) s->qwait_ns_max = w;
        { unsigned b = 0; uint64_t lim = 1000000ull; while (b < 7 && w >= lim) { b++; lim <<= 1; } s->qwait_hist[b]++; }
    }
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

/* Sleeps while nothing is queued; while work is queued, until the stall threshold could be reached. */
static void* spu_slots_monitor(void* p)
{
    spu_task_slots* s = (spu_task_slots*)p;
#if defined(__linux__) || defined(__ANDROID__)
    pthread_setname_np(pthread_self(), "spuslots-mon");
#endif
    pthread_mutex_lock(&s->mu);
    for (;;) {
        if (!s->head) {
            pthread_cond_wait(&s->mon_cv, &s->mu);   /* submit signals when the queue becomes non-empty */
            continue;
        }
        const uint64_t due = s->last_progress_ns + spu_slots_stall_ns(s);
        const uint64_t now = spu_slots_now_ns();
        if (now < due) {
            const struct timespec until = spu_slots_abs(due);
            pthread_cond_timedwait(&s->mon_cv, &s->mu, &until);
            continue;                                /* re-evaluate: progress may have moved `due` */
        }
        spu_slot_item* it = spu_slots_dequeue(s);
        s->running++;
        s->overflow++;
        s->last_progress_ns = now;                   /* at most one extra per stall period */
        if (!spu_slots_give(s, it)) { s->running--; it->next = s->head; s->head = it; if (!s->tail) s->tail = it; s->queued++; }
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
    spu_slots_cond_init(&self.cv);
    self.id = st.id;
    spu_slots_self = &self;
    spu_slots_self_pool = s;
#if defined(__linux__) || defined(__ANDROID__)
    { char nm[16]; snprintf(nm, sizeof nm, "spuslot%d", st.id); pthread_setname_np(pthread_self(), nm); }
#endif
    spu_slots_pin_self(s);
    spu_slot_item* it = st.first;
    for (;;) {
        const uint64_t t0 = spu_slots_now_ns();
        it->run(it->arg);          /* the run function may free the record `it` lives in */
        const uint64_t t1 = spu_slots_now_ns();
        pthread_mutex_lock(&s->mu);
        s->last_progress_ns = t1;
        s->task_ns_avg = s->task_ns_avg ? s->task_ns_avg - s->task_ns_avg / 8 + (t1 - t0) / 8 : (t1 - t0);
        s->running--;
        if (s->head && s->running < s->slots) {   /* keep the slot: take the next task here */
            s->running++;
            it = spu_slots_dequeue(s);
            /* and if the limit was raised meanwhile, hand more queued tasks to other workers */
            while (s->head && s->running < s->slots) {
                spu_slot_item* more = spu_slots_dequeue(s);
                s->running++;
                if (!spu_slots_give(s, more)) { s->running--; more->next = s->head; s->head = more; if (!s->tail) s->tail = more; s->queued++; break; }
            }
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
        const struct timespec until = spu_slots_abs(spu_slots_now_ns() + (uint64_t)s->idle_ms * 1000000ull);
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
            spu_slots_self = NULL;
            spu_slots_self_pool = NULL;
            return NULL;
        }
        pthread_mutex_unlock(&s->mu);
    }
}

/* Run `run(arg)` in a slot: now if one is free, else when one frees up. 1 on success. */
static inline int spu_task_slots_submit(spu_task_slots* s, spu_slot_item* it, void (*run)(void*), void* arg)
{
    it->run = run; it->arg = arg; it->next = NULL;
    if (!s->inited) spu_task_slots_init(s, s->slots);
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
        if (!s->head) {
            s->last_progress_ns = spu_slots_now_ns();   /* the stall clock starts when work starts waiting */
            pthread_cond_signal(&s->mon_cv);             /* the monitor sleeps while the queue is empty */
        }
        spu_slots_enqueue(s, it);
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
        if (!spu_slots_give(s, it)) { s->running--; it->next = s->head; s->head = it; if (!s->tail) s->tail = it; s->queued++; }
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

/* One line of counters for a stats file / log; `reset` clears qwait_ns_max. Caller holds no lock. */
static inline int spu_task_slots_stats(spu_task_slots* s, char* buf, size_t n, int reset)
{
    pthread_mutex_lock(&s->mu);
    const int r = snprintf(buf, n, "tasks=%llu direct=%llu queued=%llu overflow=%llu blocks=%llu spinhits=%llu "
                           "threads=%u created=%llu slots=%u qwait_us_total=%llu qwait_us_max=%llu task_us_avg=%llu "
                           "stall_us=%llu qwait_hist=%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu\n",
                           s->tasks, s->direct, s->queued_total, s->overflow, s->blocks, s->spins_hit, s->threads,
                           s->created, s->slots, s->qwait_ns_total / 1000ull, s->qwait_ns_max / 1000ull,
                           (unsigned long long)(s->task_ns_avg / 1000ull),
                           (unsigned long long)(spu_slots_stall_ns(s) / 1000ull), s->qwait_hist[0], s->qwait_hist[1],
                           s->qwait_hist[2], s->qwait_hist[3], s->qwait_hist[4], s->qwait_hist[5], s->qwait_hist[6],
                           s->qwait_hist[7]);
    if (reset) s->qwait_ns_max = 0;
    pthread_mutex_unlock(&s->mu);
    return r;
}
#endif /* !_WIN32 */

#endif /* PS3RECOMP_SPU_TASK_SLOTS_H */
