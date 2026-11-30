/* B4S: the cross-thread handoffs of the GCM FIFO, two threads at a time, in the shapes the runtime
 * uses them, with the fences cellGcmSys.c / rsx_commands.c / spu_dma.h now place:
 *
 *   put    producer (the title): ring words, release, `put`  |  walker: `put`, acquire, ring words
 *   park   producer (an SPU job): block words, barrier fence, |  walker: park word; a JUMP elsewhere,
 *          then the park word patched to a JUMP to the block  |  acquire, block words
 *   get    walker: reads a ring slot, release, publishes `get` |  producer: sees `get` past the slot,
 *                                                              |  acquire, overwrites the slot
 *
 * Each word carries the round number, so a stale read (the walker seeing an older round's word
 * after a newer `put`/patch, or reading a slot the producer has already overwritten) is counted.
 * x86 (TSO) cannot show the failure; neither can qemu-user on an x86 host. Run it on an arm64 device:
 * with the fences it must report 0; built with -DNO_FENCES it is the control, and on a weakly
 * ordered core it may report stale reads.
 *   cc -O2 -pthread test_b4s_fifo_order.c -o t && ./t [rounds]        (adb: push t, run from /data/local/tmp) */
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#ifdef NO_FENCES
#define REL() atomic_signal_fence(memory_order_release)   /* compiler barrier only */
#define ACQ() atomic_signal_fence(memory_order_acquire)
#else
#define REL() atomic_thread_fence(memory_order_release)
#define ACQ() atomic_thread_fence(memory_order_acquire)
#endif

/* Plain accesses, as vm_read32/vm_write32 are (volatile only so the loops reload). */
#define RING 256
static volatile uint32_t ring[RING], ctrl_put, ctrl_get;
static volatile uint32_t block[64], park;
static long rounds;
static long stale_put, stale_park, stale_get, done_flag;

/* ---- put: the producer appends RING/4 words per round, the walker drains up to put ---- */
static void* put_producer(void* a)
{
    (void)a;
    uint32_t put = 0;
    for (long r = 1; r <= rounds; r++) {
        for (int i = 0; i < RING / 4; i++) ring[(put + i) % RING] = (uint32_t)r;
        REL();                                    /* eieio before the put store (lifted PPU_FENCE) */
        put += RING / 4;
        ctrl_put = put;
        while ((uint32_t)(put - ctrl_get) > RING / 2) { }   /* do not lap the walker */
        ACQ();                                    /* the title's own fence after polling get */
    }
    return NULL;
}
static void* put_walker(void* a)
{
    (void)a;
    uint32_t get = 0;
    while (get < (uint32_t)(rounds * (RING / 4))) {
        const uint32_t put = ctrl_put;
        ACQ();                                    /* cellGcmSys: acquire after reading put */
        for (; get != put; get++) {
            const uint32_t want = get / (RING / 4) + 1;
            if (ring[get % RING] != want) stale_put++;
        }
        REL();                                    /* gcm_publish_get */
        ctrl_get = get;
    }
    return NULL;
}

/* ---- park: the SPU fills a block, then patches the park to jump to it ---- */
static void* park_producer(void* a)
{
    (void)a;
    for (long r = 1; r <= rounds; r++) {
        while (park != 0) { }                     /* the walker resets the park once it has followed it */
        ACQ();
        for (int i = 0; i < 64; i++) block[i] = (uint32_t)r;
        REL();                                    /* mfc barrier / fenced put / tag wait */
        park = (uint32_t)r;                       /* "JUMP to the block", carrying the round */
    }
    return NULL;
}
static void* park_walker(void* a)
{
    (void)a;
    for (long r = 1; r <= rounds; r++) {
        uint32_t w;
        while ((w = park) == 0) { }               /* a self-JUMP park: re-read until patched */
        ACQ();                                    /* cellGcmSys: acquire after a branch word */
        for (int i = 0; i < 64; i++) if (block[i] != w) stale_park++;
        REL();
        park = 0;                                 /* hand the block back (the release label) */
    }
    return NULL;
}

/* ---- get: the walker publishes get after reading a slot; the producer then overwrites it ---- */
static volatile uint32_t slot, slot_get, slot_seen;
static void* get_walker(void* a)
{
    (void)a;
    for (long r = 1; r <= rounds; r++) {
        while (slot != (uint32_t)r) { }
        ACQ();
        slot_seen = slot;                         /* the command read the RSX does */
        REL();                                    /* gcm_publish_get / release label */
        slot_get = (uint32_t)r;
    }
    return NULL;
}
static void* get_producer(void* a)
{
    (void)a;
    for (long r = 1; r <= rounds; r++) {
        slot = (uint32_t)r;
        while (slot_get != (uint32_t)r) { }
        ACQ();
        if (slot_seen != (uint32_t)r) stale_get++;   /* the walker read a word from another round */
    }
    return NULL;
}

static void run(const char* name, void* (*p)(void*), void* (*c)(void*))
{
    pthread_t a, b;
    pthread_create(&a, NULL, p, NULL); pthread_create(&b, NULL, c, NULL);
    pthread_join(a, NULL); pthread_join(b, NULL);
    printf("  %-5s done\n", name);
}

int main(int argc, char** argv)
{
    rounds = argc > 1 ? atol(argv[1]) : 2000000L;
#ifdef NO_FENCES
    const char* mode = "NO_FENCES (control)";
#else
    const char* mode = "fenced";
#endif
    printf("test_b4s_fifo_order [%s] %ld rounds\n", mode, rounds);
    run("put", put_producer, put_walker);
    run("park", park_producer, park_walker);
    run("get", get_producer, get_walker);
    printf("stale reads: put=%ld park=%ld get=%ld\n", stale_put, stale_park, stale_get);
    (void)done_flag;
#ifdef NO_FENCES
    return 0;
#else
    return (stale_put || stale_park || stale_get) != 0;
#endif
}
