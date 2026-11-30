/*
 * ps3recomp - cellFiber HLE implementation
 *
 * The SDK's scheduler-based PPU fibers (see cellFiber.h). RunFibers runs on the calling PPU thread and switches to one
 * fiber at a time; a fiber runs the guest entry through the PPU thread trampoline on its own host stack with its own
 * ppu_context, whose r1 points into the guest stack the caller passed to CreateFiber. A fiber hands control back to
 * RunFibers when it blocks (WaitSignal, JoinFiber), yields or ends.
 *
 * Not modelled: the scheduler attribute and fiber attribute contents (both are zeroed on initialisation and ignored),
 * and the fiber context-switch trace/ufiber utilities of the SDK.
 */

/* Darwin gates the ucontext routines AND the shape of ucontext_t itself on _XOPEN_SOURCE, so this has to come before
 * the first system header any include below reaches -- see the static assertion further down for what defining it
 * late costs. Nothing above this line. */
#if defined(__APPLE__) && !defined(_XOPEN_SOURCE)
#  define _XOPEN_SOURCE 600
#  define _DARWIN_C_SOURCE 1   /* and back: _XOPEN_SOURCE alone hides MAP_ANONYMOUS, which vm.h uses */
#endif

#include "cellFiber.h"
#include "../../runtime/ppu/ppu_memory.h"   /* vm_base, vm_write32, vm_memset: guest EA -> host */
#include "../../runtime/syscalls/sys_ppu_thread.h"   /* ppu_context, g_ppu_thread_entry_trampoline */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#if PS3RECOMP_FIBER_HOST_AARCH64
#include "../../runtime/platform/host_fiber.h"
#else
#include <ucontext.h>

#if defined(__APPLE__)
/* getcontext() points uc_mcontext at ucontext_t's own __mcontext_data member and writes uc_mcsize (816) bytes there.
 * That member is declared only when _XOPEN_SOURCE was defined before <sys/_types/_ucontext.h> was first pulled in;
 * without it the struct is the 64-byte header alone and every getcontext, swapcontext and makecontext writes 752
 * bytes off the end of it. The define above is the fix; this is the tripwire, because moving an #include up here
 * would silently undo it. */
_Static_assert(sizeof(ucontext_t) > 64,
               "ucontext_t has no embedded machine state: _XOPEN_SOURCE was "
               "defined too late and getcontext will write past the struct");
#endif
#endif
#endif

extern PPU_THREAD_LOCAL ppu_context* g_active_ctx;

/* Host stack of each fiber. The guest stack is separate: it holds the guest's own frames, this one the host frames of
 * the lifted code and of the trampoline. */
#define FIBER_HOST_STACK   (4u * 1024u * 1024u)
/* Smallest guest stack CreateFiber accepts. */
#define FIBER_MIN_STACK    0x400u
/* Guest stack bytes kept free above the initial r1 (the ABI's back chain and register save area). */
#define FIBER_STACK_TOP_PAD 0x100u
/* r3 for the fiber's thread id when it is created outside a PPU thread. */
#define FIBER_FALLBACK_THREAD_ID 0x7FFF0000ull

/* ---------------------------------------------------------------------------
 * State
 *
 * One lock covers all of it, and one condition variable wakes everyone who waits on it: a RunFibers loop with nothing
 * to run (its fibers wait for a signal another thread sends), and JoinFiber callers outside any fiber. Guest
 * addresses name fibers and schedulers, never host pointers, so a waiter that wakes after FinalizeScheduler finds the
 * object gone instead of freed memory.
 * -----------------------------------------------------------------------*/

enum { F_READY, F_RUNNING, F_WAIT_SIGNAL, F_WAIT_JOIN, F_DONE };

typedef struct Sched Sched;
typedef struct Fiber Fiber;

struct Fiber {
    Fiber*  next;                /* every fiber of every scheduler */
    Sched*  sched;
    u32     ea;                  /* the guest CellFiberPpu */
    u32     opd;
    u32     priority;
    u32     stack_ea;
    u32     stack_size;
    u64     arg;
    u64     seq;                 /* position in the run queue: creation order, then the last yield */
    int     state;
    int     signal_pending;      /* a SendSignal arrived before the WaitSignal */
    u32     join_ea;             /* F_WAIT_JOIN: the fiber waited for */
    s32     status;
    /* B4S: cellFiberPpuContext* contexts reuse this record, run by a per-thread runner. */
    int     ctx_req;             /* why the context handed control back: CTX_REQ_* */
    u32     ctx_target;          /* CTX_REQ_SWITCH: the context to run next */
    s32     ctx_cause;           /* CTX_REQ_RETURN: cellFiberPpuContextReturnToThread's cause */
    u32     ctx_from;            /* the context (0: the thread) that last handed control to this one */
#ifdef _WIN32
    void*   host_fiber;
#elif PS3RECOMP_FIBER_HOST_AARCH64
    ps3_host_fiber host;
#else
    ucontext_t uc;
    void*   host_stack;
#endif
    ppu_context ctx;
};

struct Sched {
    Sched*  next;
    u32     ea;                  /* the guest CellFiberPpuScheduler */
    int     running;             /* a thread is inside RunFibers */
#ifdef _WIN32
    void*   back;                /* RunFibers' fiber while it runs one */
#elif PS3RECOMP_FIBER_HOST_AARCH64
    ps3_host_runner back;        /* RunFibers' saved context while it runs one */
#else
    ucontext_t back;             /* RunFibers' context while it runs one */
#endif
};

static Sched* s_scheds;
static Fiber* s_fibers;
static u64    s_seq;

/* The fiber running on this host thread, if any. */
static PPU_THREAD_LOCAL Fiber* t_cur;

#ifdef _WIN32
static SRWLOCK            s_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE s_cv   = CONDITION_VARIABLE_INIT;
#  define LOCK()    AcquireSRWLockExclusive(&s_lock)
#  define UNLOCK()  ReleaseSRWLockExclusive(&s_lock)
#  define WAIT()    SleepConditionVariableSRW(&s_cv, &s_lock, INFINITE, 0)
#  define WAKE()    WakeAllConditionVariable(&s_cv)
#else
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  s_cv   = PTHREAD_COND_INITIALIZER;
#  define LOCK()    pthread_mutex_lock(&s_lock)
#  define UNLOCK()  pthread_mutex_unlock(&s_lock)
#  define WAIT()    pthread_cond_wait(&s_cv, &s_lock)
#  define WAKE()    pthread_cond_broadcast(&s_cv)
#endif

/* Lookups; the lock is held. */
static Sched* find_sched(u32 ea)
{
    for (Sched* s = s_scheds; s; s = s->next)
        if (s->ea == ea) return s;
    return NULL;
}

static Fiber* find_fiber(u32 ea)
{
    for (Fiber* f = s_fibers; f; f = f->next)
        if (f->ea == ea) return f;
    return NULL;
}

/* The READY fiber of the scheduler with the lowest priority number; creation (or last yield) order among equals. */
static Fiber* pick_runnable(const Sched* s)
{
    Fiber* best = NULL;
    for (Fiber* f = s_fibers; f; f = f->next) {
        if (f->sched != s || f->state != F_READY) continue;
        if (!best || f->priority < best->priority ||
            (f->priority == best->priority && f->seq < best->seq))
            best = f;
    }
    return best;
}

/* Every fiber of the scheduler has ended (or it has none). */
static int all_done(const Sched* s)
{
    for (const Fiber* f = s_fibers; f; f = f->next)
        if (f->sched == s && f->state != F_DONE) return 0;
    return 1;
}

/* ---------------------------------------------------------------------------
 * Host context switching: fibers on Windows, ucontext on the other hosts, or
 * the explicit Apple AArch64 switch (PS3RECOMP_FIBER_BACKEND=aarch64).
 * RunFibers' own context is the "back" one every fiber returns to when it
 * blocks, yields or ends.
 * -----------------------------------------------------------------------*/

static void fiber_body(Fiber* f);

#ifdef _WIN32
static VOID CALLBACK fiber_entry(void* p)
{
    fiber_body((Fiber*)p);
}

static int host_create(Fiber* f)
{
    f->host_fiber = CreateFiberEx(0, FIBER_HOST_STACK, 0, fiber_entry, f);
    return f->host_fiber != NULL;
}

/* Releases the host stack. The fiber must not be the one running, nor be resumed again. */
static void host_destroy(Fiber* f)
{
    if (f->host_fiber) DeleteFiber(f->host_fiber);
    f->host_fiber = NULL;
}

/* RunFibers -> fiber. The calling thread becomes a fiber itself on first use. */
static void host_resume(Sched* s, Fiber* f)
{
    if (!IsThreadAFiber()) ConvertThreadToFiber(NULL);
    s->back = GetCurrentFiber();
    SwitchToFiber(f->host_fiber);
}

static void host_yield(Fiber* f)
{
    SwitchToFiber(f->sched->back);
}
#elif PS3RECOMP_FIBER_HOST_AARCH64
static void fiber_entry(void* p)
{
    fiber_body((Fiber*)p);
}

static int host_create(Fiber* f)
{
    return ps3_host_fiber_create(&f->host, FIBER_HOST_STACK, fiber_entry, f, f->ea) == 0;
}

/* Releases the guarded host stack. The fiber must not be the one running, nor be resumed again. */
static void host_destroy(Fiber* f)
{
    ps3_host_fiber_destroy(&f->host);
}

static void host_resume(Sched* s, Fiber* f)
{
    ps3_host_fiber_resume(&s->back, &f->host);
}

static void host_yield(Fiber* f)
{
    ps3_host_fiber_yield(&f->host);
}
#else
static void fiber_entry(unsigned hi, unsigned lo)
{
    fiber_body((Fiber*)(((uintptr_t)hi << 32) | lo));
}

static int host_create(Fiber* f)
{
    f->host_stack = malloc(FIBER_HOST_STACK);
    if (!f->host_stack) return 0;
    getcontext(&f->uc);
    f->uc.uc_stack.ss_sp   = f->host_stack;
    f->uc.uc_stack.ss_size = FIBER_HOST_STACK;
    f->uc.uc_link          = NULL;
    uintptr_t p = (uintptr_t)f;
    makecontext(&f->uc, (void (*)(void))fiber_entry, 2, (unsigned)(p >> 32), (unsigned)(p & 0xFFFFFFFFu));
    return 1;
}

/* Releases the host stack. The fiber must not be the one running, nor be resumed again. */
static void host_destroy(Fiber* f)
{
    free(f->host_stack);
    f->host_stack = NULL;
}

static void host_resume(Sched* s, Fiber* f)
{
    swapcontext(&s->back, &f->uc);
}

static void host_yield(Fiber* f)
{
    swapcontext(&f->uc, &f->sched->back);
}
#endif

/* The fiber has ended with `status`: record it and make the fibers that joined it runnable. The lock is held. */
static void fiber_finish_locked(Fiber* f, s32 status)
{
    f->status = status;
    f->state  = F_DONE;
    for (Fiber* g = s_fibers; g; g = g->next)
        if (g->state == F_WAIT_JOIN && g->join_ea == f->ea) g->state = F_READY;
}

/* Leaves the fiber for good, back into RunFibers. */
static void fiber_leave(Fiber* f)
{
#ifdef _WIN32
    SwitchToFiber(f->sched->back);
#elif PS3RECOMP_FIBER_HOST_AARCH64
    ps3_host_fiber_exit(&f->host);
#else
    setcontext(&f->sched->back);
#endif
    abort();                     /* an ended fiber is never resumed */
}

/* The fiber's first and last frame, on its own host stack. */
static void fiber_body(Fiber* f)
{
    f->ctx.gpr[1] = (f->stack_ea + f->stack_size - FIBER_STACK_TOP_PAD) & ~0xFull;
    f->ctx.gpr[3] = f->arg;
    f->ctx.cia    = f->opd;
    if (g_ppu_thread_entry_trampoline)
        g_ppu_thread_entry_trampoline(&f->ctx);   /* runs the entry to completion; its r3 is the status */

    LOCK();
    fiber_finish_locked(f, (s32)f->ctx.gpr[3]);
    UNLOCK();
    WAKE();
    fiber_leave(f);
}

/* ---------------------------------------------------------------------------
 * Initialisation
 * -----------------------------------------------------------------------*/

s32 _cellFiberPpuInitialize(void)
{
    return CELL_OK;
}

s32 _cellFiberPpuSchedulerAttributeInitialize(CellFiberPpuSchedulerAttribute* attr, u32 sdkVersion)
{
    (void)sdkVersion;
    if (!attr) return (s32)CELL_FIBER_ERROR_NULL_POINTER;
    vm_memset((u32)(uintptr_t)attr, 0, CELL_FIBER_PPU_SCHEDULER_ATTRIBUTE_SIZE);
    return CELL_OK;
}

s32 _cellFiberPpuAttributeInitialize(CellFiberPpuAttribute* attr, u32 sdkVersion)
{
    (void)sdkVersion;
    if (!attr) return (s32)CELL_FIBER_ERROR_NULL_POINTER;
    vm_memset((u32)(uintptr_t)attr, 0, CELL_FIBER_PPU_ATTRIBUTE_SIZE);
    return CELL_OK;
}

s32 cellFiberPpuInitializeScheduler(CellFiberPpuScheduler* scheduler, const CellFiberPpuSchedulerAttribute* attr)
{
    (void)attr;
    const u32 ea = (u32)(uintptr_t)scheduler;
    if (!ea) return (s32)CELL_FIBER_ERROR_NULL_POINTER;
    if (ea % CELL_FIBER_PPU_SCHEDULER_ALIGN) return (s32)CELL_FIBER_ERROR_ALIGN;

    LOCK();
    s32 rc = CELL_OK;
    if (find_sched(ea)) {
        rc = (s32)CELL_FIBER_ERROR_STAT;
    } else {
        Sched* s = (Sched*)calloc(1, sizeof *s);
        if (!s) {
            rc = (s32)CELL_FIBER_ERROR_NOMEM;
        } else {
            s->ea   = ea;
            s->next = s_scheds;
            s_scheds = s;
        }
    }
    UNLOCK();
    return rc;
}

s32 cellFiberPpuFinalizeScheduler(CellFiberPpuScheduler* scheduler)
{
    const u32 ea = (u32)(uintptr_t)scheduler;
    if (!ea) return (s32)CELL_FIBER_ERROR_NULL_POINTER;

    LOCK();
    Sched* s = find_sched(ea);
    s32 rc = CELL_OK;
    if (!s) {
        rc = (s32)CELL_FIBER_ERROR_INVAL;
    } else if (s->running) {
        rc = (s32)CELL_FIBER_ERROR_STAT;
    } else {
        /* Fibers that never ran to their end are dropped with their host stacks. Nothing resumes them: RunFibers is
         * not running, and a JoinFiber waiting for one finds it gone and fails with INVAL. */
        for (Fiber** pf = &s_fibers; *pf;) {
            Fiber* f = *pf;
            if (f->sched == s) {
                *pf = f->next;
                host_destroy(f);
                free(f);
            } else {
                pf = &f->next;
            }
        }
        for (Sched** ps = &s_scheds; *ps; ps = &(*ps)->next) {
            if (*ps == s) { *ps = s->next; break; }
        }
        free(s);
    }
    UNLOCK();
    WAKE();
    return rc;
}

s32 cellFiberPpuCreateFiber(CellFiberPpuScheduler* scheduler, CellFiberPpu* fiber, u32 entry, u64 arg,
                            u32 priority, void* eaStack, u32 sizeStack, const CellFiberPpuAttribute* attr)
{
    (void)attr;
    const u32 sched_ea = (u32)(uintptr_t)scheduler;
    const u32 fiber_ea = (u32)(uintptr_t)fiber;
    const u32 stack_ea = (u32)(uintptr_t)eaStack;
    if (!sched_ea || !fiber_ea || !entry || !stack_ea) return (s32)CELL_FIBER_ERROR_NULL_POINTER;
    if (fiber_ea % CELL_FIBER_PPU_ALIGN) return (s32)CELL_FIBER_ERROR_ALIGN;
    if (sizeStack < FIBER_MIN_STACK) return (s32)CELL_FIBER_ERROR_INVAL;

    Fiber* f = (Fiber*)calloc(1, sizeof *f);
    if (!f) return (s32)CELL_FIBER_ERROR_NOMEM;
    f->ea         = fiber_ea;
    f->opd        = entry;
    f->arg        = arg;
    f->priority   = priority;
    f->stack_ea   = stack_ea;
    f->stack_size = sizeStack;
    f->state      = F_READY;

    /* r13 stays the creator's, so the fiber's TLS is the creating thread's (0 lets the trampoline pick a block). */
    const ppu_context* parent = g_active_ctx;
    f->ctx.gpr[13]   = parent ? parent->gpr[13] : 0;
    f->ctx.thread_id = parent ? parent->thread_id : FIBER_FALLBACK_THREAD_ID;

    if (!host_create(f)) {
        free(f);
        return (s32)CELL_FIBER_ERROR_NOMEM;
    }

    LOCK();
    Sched* s = find_sched(sched_ea);
    s32 rc = CELL_OK;
    if (!s) {
        rc = (s32)CELL_FIBER_ERROR_INVAL;
    } else if (find_fiber(fiber_ea)) {
        rc = (s32)CELL_FIBER_ERROR_STAT;
    } else {
        f->sched = s;
        f->seq   = s_seq++;
        f->next  = s_fibers;
        s_fibers = f;
    }
    UNLOCK();
    if (rc != CELL_OK) {
        host_destroy(f);
        free(f);
        return rc;
    }
    WAKE();
    return CELL_OK;
}

/* ---------------------------------------------------------------------------
 * Running
 * -----------------------------------------------------------------------*/

s32 cellFiberPpuRunFibers(CellFiberPpuScheduler* scheduler)
{
    const u32 ea = (u32)(uintptr_t)scheduler;
    if (!ea) return (s32)CELL_FIBER_ERROR_NULL_POINTER;

    LOCK();
    Sched* s = find_sched(ea);
    if (!s) { UNLOCK(); return (s32)CELL_FIBER_ERROR_INVAL; }
    if (s->running || t_cur) { UNLOCK(); return (s32)CELL_FIBER_ERROR_STAT; }
    s->running = 1;

    for (;;) {
        Fiber* f = pick_runnable(s);
        if (!f) {
            if (all_done(s)) break;
            WAIT();              /* its fibers wait for a signal, or a join, that another thread delivers */
            continue;
        }
        f->state = F_RUNNING;
        UNLOCK();

        ppu_context* saved_active = g_active_ctx;
        t_cur        = f;
        g_active_ctx = &f->ctx;
        host_resume(s, f);       /* back here when f blocks, yields or ends */
        g_active_ctx = saved_active;
        t_cur        = NULL;

        LOCK();
        if (f->state == F_DONE)
            host_destroy(f);     /* off its stack now; the Fiber stays for JoinFiber's status */
    }
    s->running = 0;
    UNLOCK();
    return CELL_OK;
}

s32 cellFiberPpuWaitSignal(void)
{
    Fiber* f = t_cur;
    if (!f) return (s32)CELL_FIBER_ERROR_PERM;

    LOCK();
    if (f->signal_pending) {
        f->signal_pending = 0;
        UNLOCK();
        return CELL_OK;
    }
    f->state = F_WAIT_SIGNAL;
    UNLOCK();
    host_yield(f);               /* RunFibers runs the others until SendSignal makes this one ready */
    return CELL_OK;
}

s32 cellFiberPpuSendSignal(CellFiberPpu* fiber, u32* numWorker)
{
    const u32 ea = (u32)(uintptr_t)fiber;
    if (!ea) return (s32)CELL_FIBER_ERROR_NULL_POINTER;

    LOCK();
    Fiber* f = find_fiber(ea);
    if (!f) { UNLOCK(); return (s32)CELL_FIBER_ERROR_INVAL; }
    if (f->state == F_WAIT_SIGNAL)  f->state = F_READY;
    else if (f->state != F_DONE)    f->signal_pending = 1;
    UNLOCK();
    WAKE();
    if (numWorker) vm_write32((u32)(uintptr_t)numWorker, 0);
    return CELL_OK;
}

s32 cellFiberPpuYield(void)
{
    Fiber* f = t_cur;
    if (!f) return (s32)CELL_FIBER_ERROR_PERM;

    LOCK();
    f->state = F_READY;
    f->seq   = s_seq++;          /* behind the other fibers of its priority */
    UNLOCK();
    host_yield(f);
    return CELL_OK;
}

s32 cellFiberPpuExit(s32 status)
{
    Fiber* f = t_cur;
    if (!f) return (s32)CELL_FIBER_ERROR_PERM;

    LOCK();
    fiber_finish_locked(f, status);
    UNLOCK();
    WAKE();
    fiber_leave(f);
    return CELL_OK;              /* not reached */
}

CellFiberPpu* cellFiberPpuSelf(void)
{
    const Fiber* f = t_cur;
    return (CellFiberPpu*)(uintptr_t)(f ? f->ea : 0);
}

/* Waits for the fiber to end and returns its exit status. Called from a fiber it hands control back to RunFibers
 * meanwhile (blocking the host thread would stop the scheduler that has to run the fiber waited for); from any other
 * thread it blocks. */
s32 cellFiberPpuJoinFiber(CellFiberPpu* fiber, s32* status)
{
    const u32 ea = (u32)(uintptr_t)fiber;
    if (!ea) return (s32)CELL_FIBER_ERROR_NULL_POINTER;

    Fiber* self = t_cur;
    LOCK();
    Fiber* f = find_fiber(ea);
    if (!f || f == self) { UNLOCK(); return (s32)CELL_FIBER_ERROR_INVAL; }
    if (self && f->state != F_DONE) {
        self->state   = F_WAIT_JOIN;
        self->join_ea = ea;
        UNLOCK();
        host_yield(self);        /* ready again once the fiber has ended */
        LOCK();
        self->join_ea = 0;
    }
    while ((f = find_fiber(ea)) != NULL && f->state != F_DONE)
        WAIT();
    s32 rc = CELL_OK;
    if (!f) rc = (s32)CELL_FIBER_ERROR_INVAL;      /* the scheduler was finalized under the join */
    else if (status) vm_write32((u32)(uintptr_t)status, (u32)f->status);
    UNLOCK();
    return rc;
}

/* ---------------------------------------------------------------------------
 * B4S: contexts (cellFiberPpuContext*), the SDK's scheduler-less layer.
 *
 * A context is a Fiber record with no scheduler of its own. cellFiberPpuContextRun runs one on the calling PPU thread
 * through a per-thread runner; a context hands control back to that runner to switch to another context (the runner
 * resumes the target) or to return to the thread. So every switch goes context -> runner -> context, on the thread
 * that called Run, whichever thread ran the context before. Contexts live in their own list, never in s_fibers.
 * -----------------------------------------------------------------------*/

enum { CTX_REQ_NONE, CTX_REQ_SWITCH, CTX_REQ_RETURN };

static Fiber* s_ctxs;

/* The runner of contexts on this host thread; zero until its first Run. */
static PPU_THREAD_LOCAL Sched t_ctx_runner;

/* Lock held. */
static Fiber* find_ctx(u32 ea)
{
    for (Fiber* f = s_ctxs; f; f = f->next)
        if (f->ea == ea) return f;
    return NULL;
}

/* Frees a context that is not running; a suspended one's host frames are abandoned. */
static void ctx_destroy(Fiber* f)
{
#if PS3RECOMP_FIBER_HOST_AARCH64
    if (f->host.state == PS3_HOST_FIBER_SUSPENDED) f->host.state = PS3_HOST_FIBER_EXITED;
#endif
    host_destroy(f);
    free(f);
}

s32 _cellFiberPpuContextAttributeInitialize(CellFiberPpuContextAttribute* attr, u32 sdkVersion)
{
    (void)sdkVersion;
    /* Only the name and debugger flags live there, and nothing reads them back: leave the guest's bytes alone. */
    return attr ? CELL_OK : (s32)CELL_FIBER_ERROR_NULL_POINTER;
}

s32 cellFiberPpuContextInitialize(CellFiberPpuContext* context, u32 entry, u64 arg, void* eaStack, u32 sizeStack,
                                  const CellFiberPpuContextAttribute* attr)
{
    (void)attr;
    const u32 ea       = (u32)(uintptr_t)context;
    const u32 stack_ea = (u32)(uintptr_t)eaStack;
    if (!ea || !entry || !stack_ea) return (s32)CELL_FIBER_ERROR_NULL_POINTER;
    if (ea % CELL_FIBER_PPU_CONTEXT_ALIGN) return (s32)CELL_FIBER_ERROR_ALIGN;
    if (sizeStack < FIBER_MIN_STACK) return (s32)CELL_FIBER_ERROR_INVAL;

    Fiber* f = (Fiber*)calloc(1, sizeof *f);
    if (!f) return (s32)CELL_FIBER_ERROR_NOMEM;
    f->ea         = ea;
    f->opd        = entry;
    f->arg        = arg;
    f->stack_ea   = stack_ea;
    f->stack_size = sizeStack;
    f->state      = F_READY;
    const ppu_context* parent = g_active_ctx;
    f->ctx.gpr[13]   = parent ? parent->gpr[13] : 0;
    f->ctx.thread_id = parent ? parent->thread_id : FIBER_FALLBACK_THREAD_ID;
    if (!host_create(f)) {
        free(f);
        return (s32)CELL_FIBER_ERROR_NOMEM;
    }

    LOCK();
    s32 rc = CELL_OK;
    if (find_ctx(ea)) {
        rc = (s32)CELL_FIBER_ERROR_STAT;
    } else {
        f->next = s_ctxs;
        s_ctxs  = f;
    }
    UNLOCK();
    if (rc != CELL_OK) ctx_destroy(f);
    return rc;
}

s32 cellFiberPpuContextFinalize(CellFiberPpuContext* context)
{
    const u32 ea = (u32)(uintptr_t)context;
    if (!ea) return (s32)CELL_FIBER_ERROR_NULL_POINTER;

    LOCK();
    Fiber* f = find_ctx(ea);
    s32 rc = CELL_OK;
    if (!f) {
        rc = (s32)CELL_FIBER_ERROR_INVAL;
    } else if (f->state == F_RUNNING) {
        rc = (s32)CELL_FIBER_ERROR_STAT;
    } else {
        for (Fiber** pf = &s_ctxs; *pf; pf = &(*pf)->next) {
            if (*pf == f) { *pf = f->next; break; }
        }
    }
    UNLOCK();
    if (rc == CELL_OK) ctx_destroy(f);
    return rc;
}

/* Runs `context` on the calling thread until a context returns to the thread (or the running one's entry ends).
 * `*cause` gets the ReturnToThread cause (0 when an entry ended), `*fiberFrom` the context that came back. */
s32 cellFiberPpuContextRun(CellFiberPpuContext* context, s32* cause, CellFiberPpuContext** fiberFrom,
                           const CellFiberPpuContextExecutionOption* option)
{
    (void)option;
    u32 ea = (u32)(uintptr_t)context;
    if (!ea) return (s32)CELL_FIBER_ERROR_NULL_POINTER;
    if (t_cur) return (s32)CELL_FIBER_ERROR_PERM;    /* only a thread runs contexts */

    Sched* runner = &t_ctx_runner;
    const ppu_context* caller = g_active_ctx;
    u32 from = 0;
    s32 result_cause = 0;
    for (;;) {
        LOCK();
        Fiber* f = find_ctx(ea);
        if (!f || f->state != F_READY) {
            UNLOCK();
            return f ? (s32)CELL_FIBER_ERROR_STAT : (s32)CELL_FIBER_ERROR_INVAL;
        }
        f->state    = F_RUNNING;
        f->sched    = runner;
        f->ctx_from = from;
        f->ctx_req  = CTX_REQ_NONE;
        UNLOCK();

        /* r13 and the thread id are the running thread's, as on the PPU, where a switch leaves r13 alone. */
        if (caller) {
            f->ctx.gpr[13]   = caller->gpr[13];
            f->ctx.thread_id = caller->thread_id;
        }
        ppu_context* saved_active = g_active_ctx;
        t_cur        = f;
        g_active_ctx = &f->ctx;
        host_resume(runner, f);  /* back here when the context switches, returns or ends */
        g_active_ctx = saved_active;
        t_cur        = NULL;

        LOCK();
        if (f->state == F_DONE) {
            result_cause = 0;
        } else if (f->ctx_req == CTX_REQ_SWITCH) {
            f->state = F_READY;
            from = f->ea;
            ea   = f->ctx_target;
            UNLOCK();
            continue;
        } else {
            f->state = F_READY;
            result_cause = f->ctx_cause;
        }
        UNLOCK();
        if (cause) vm_write32((u32)(uintptr_t)cause, (u32)result_cause);
        if (fiberFrom) vm_write32((u32)(uintptr_t)fiberFrom, f->ea);
        return CELL_OK;
    }
}

/* From a context: run `context` instead; returns once some context switches back. `*fiberFrom` names it. */
s32 cellFiberPpuContextSwitch(CellFiberPpuContext* context, CellFiberPpuContext** fiberFrom,
                              const CellFiberPpuContextExecutionOption* option)
{
    (void)option;
    Fiber* self = t_cur;
    const u32 ea = (u32)(uintptr_t)context;
    if (!ea) return (s32)CELL_FIBER_ERROR_NULL_POINTER;
    if (!self || self->sched != &t_ctx_runner) return (s32)CELL_FIBER_ERROR_PERM;
    if (ea == self->ea) {
        if (fiberFrom) vm_write32((u32)(uintptr_t)fiberFrom, self->ea);
        return CELL_OK;
    }
    LOCK();
    Fiber* target = find_ctx(ea);
    s32 rc = !target ? (s32)CELL_FIBER_ERROR_INVAL : target->state != F_READY ? (s32)CELL_FIBER_ERROR_STAT : CELL_OK;
    UNLOCK();
    if (rc != CELL_OK) return rc;

    self->ctx_req    = CTX_REQ_SWITCH;
    self->ctx_target = ea;
    host_yield(self);            /* the runner resumes the target; we continue when switched back to */
    if (fiberFrom) vm_write32((u32)(uintptr_t)fiberFrom, self->ctx_from);
    return CELL_OK;
}

CellFiberPpuContext* cellFiberPpuContextSelf(void)
{
    const Fiber* f = t_cur;
    return (CellFiberPpuContext*)(uintptr_t)(f && f->sched == &t_ctx_runner ? f->ea : 0);
}

/* From a context: back to the thread in cellFiberPpuContextRun with `cause`. Returns when the context runs again. */
s32 cellFiberPpuContextReturnToThread(s32 cause)
{
    Fiber* self = t_cur;
    if (!self || self->sched != &t_ctx_runner) return (s32)CELL_FIBER_ERROR_PERM;
    self->ctx_req   = CTX_REQ_RETURN;
    self->ctx_cause = cause;
    host_yield(self);
    return CELL_OK;
}
