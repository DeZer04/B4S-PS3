#!/usr/bin/env python3
"""Wire runtime/spu/spu_task_slots.h into a ps3recomp runtime tree (research/spu-slots).

  apply_spu_slots.py ENGINE_ROOT

Anchor-based, so the same edit applies to the merged engine and to the older 2026-11-26 tree used for the
local A/B. Idempotent. Edits:
  spu_workload.c: a spu_slot_item in spu_async_job; the slot scheduler in front of the task pool in
                  spu_workload_dispatch_async (PS3RECOMP_SPU_TASK_SLOTS=N > 0); slot release around the
                  WAIT_SIGNAL park; the thread-locals and spu_task_slots_block_begin/end.
  spu_channels.c: slot release around spu_ch_wait's OS wait.
"""
import os, sys

root = sys.argv[1]
W = os.path.join(root, "runtime/spu/spu_workload.c")
C = os.path.join(root, "runtime/spu/spu_channels.c")


def edit(path, pairs):
    s = open(path, encoding="utf-8", newline="").read()
    nl = "\r\n" if "\r\n" in s else "\n"
    s = s.replace("\r\n", "\n")
    if "spu_task_slots" in s:
        print("already applied:", path)
        return
    for old, new, count in pairs:
        n = s.count(old)
        if n != count:
            raise SystemExit("%s: anchor found %d times (want %d): %r" % (path, n, count, old[:70]))
        s = s.replace(old, new)
    open(path, "w", encoding="utf-8", newline="").write(s.replace("\n", nl))
    print("edited:", path)


edit(W, [
    ('#include "spu_task_pool.h"              /* PS3RECOMP_SPU_TASK_POOL */\n',
     '#include "spu_task_pool.h"              /* PS3RECOMP_SPU_TASK_POOL */\n'
     '#include "spu_task_slots.h"             /* PS3RECOMP_SPU_TASK_SLOTS (B4S research) */\n', 1),
    ('    spu_task_pool_item  pool_item;    /* PS3RECOMP_SPU_TASK_POOL hand-off */\n',
     '    spu_task_pool_item  pool_item;    /* PS3RECOMP_SPU_TASK_POOL hand-off */\n'
     '#ifndef _WIN32\n'
     '    spu_slot_item       slot_item;    /* PS3RECOMP_SPU_TASK_SLOTS hand-off */\n'
     '#endif\n', 1),
    ('static void spu_async_pool_run(void* p) { spu_async_run((spu_async_job*)p); }\n#endif\n',
     'static void spu_async_pool_run(void* p) { spu_async_run((spu_async_job*)p); }\n'
     '\n'
     '/* B4S research: PS3RECOMP_SPU_TASK_SLOTS=N (N > 0): at most N async SPU tasks run at once, on a few reused\n'
     ' * workers (spu_task_slots.h). PS3RECOMP_SPU_TASK_SPIN_US (default 50), PS3RECOMP_SPU_TASK_STALL_MS\n'
     ' * (default 4), PS3RECOMP_SPU_TASK_CPUS (e.g. 4-7). Overrides PS3RECOMP_SPU_TASK_POOL. */\n'
     'static spu_task_slots s_spu_slots = { .mu = PTHREAD_MUTEX_INITIALIZER, .mon_cv = PTHREAD_COND_INITIALIZER };\n'
     '__thread spu_slot_worker* spu_slots_self;\n'
     '__thread spu_task_slots*  spu_slots_self_pool;\n'
     'static __thread int s_slot_block_depth;\n'
     '/* PS3RECOMP_SPU_TASK_SLOTS_CTL=<file>: the file holds N and is re-read every 250 ms, so one run can switch\n'
     ' * between the task pool (0) and N slots for an in-run A/B. */\n'
     'static int spu_task_slots_enabled(void)\n'
     '{\n'
     '    static int on = -1;\n'
     '    static const char* ctl;\n'
     '    static uint64_t next_ns;\n'
     '    int v = __atomic_load_n(&on, __ATOMIC_ACQUIRE);\n'
     '    if (v >= 0 && (!ctl || spu_slots_now_ns() < __atomic_load_n(&next_ns, __ATOMIC_RELAXED))) return v;\n'
     '    pthread_mutex_lock(&s_spu_slots.mu);\n'
     '    int n;\n'
     '    if (on < 0) {\n'
     '        const char* e = ps3_env_once("PS3RECOMP_SPU_TASK_SLOTS");\n'
     '        const char* sp = ps3_env_once("PS3RECOMP_SPU_TASK_SPIN_US");\n'
     '        const char* st = ps3_env_once("PS3RECOMP_SPU_TASK_STALL_MS");\n'
     '        n = e ? atoi(e) : 0;\n'
     '        ctl = ps3_env_once("PS3RECOMP_SPU_TASK_SLOTS_CTL");\n'
     '        s_spu_slots.slots = n > 0 ? (unsigned)n : 1u;\n'
     '        s_spu_slots.spin_us = sp ? (unsigned)atoi(sp) : 50u;\n'
     '        s_spu_slots.stall_ms = st ? (unsigned)atoi(st) : 4u;\n'
     '        s_spu_slots.idle_ms = 2000u;\n'
     '        s_spu_slots.stack_size = (size_t)256u << 20;\n'
     '        spu_slots_parse_cpus(&s_spu_slots, ps3_env_once("PS3RECOMP_SPU_TASK_CPUS"));\n'
     '    } else {\n'
     '        n = on ? (int)s_spu_slots.slots : 0;\n'
     '    }\n'
     '    if (ctl && spu_slots_now_ns() >= next_ns) {\n'
     '        FILE* f = fopen(ctl, "r");\n'
     '        int m;\n'
     '        if (f) { if (fscanf(f, "%d", &m) == 1) n = m; fclose(f); }\n'
     '        __atomic_store_n(&next_ns, spu_slots_now_ns() + 250000000ull, __ATOMIC_RELAXED);\n'
     '    }\n'
     '    if (on < 0 || on != (n > 0) || (n > 0 && (unsigned)n != s_spu_slots.slots))\n'
     '        fprintf(stderr, "[spu_workload] SPU task slots: %d (spin %u us, stall %u ms, cpus %s)%s\\n", n > 0 ? n : 0,\n'
     '                s_spu_slots.spin_us, s_spu_slots.stall_ms, s_spu_slots.have_cpus ? "pinned" : "any",\n'
     '                n > 0 ? "" : " -> off: the task pool runs new tasks");\n'
     '    if (n > 0) s_spu_slots.slots = (unsigned)n;\n'
     '    __atomic_store_n(&on, n > 0, __ATOMIC_RELEASE);\n'
     '    pthread_mutex_unlock(&s_spu_slots.mu);\n'
     '    return n > 0;\n'
     '}\n'
     '/* A task about to block in the OS gives its run slot to a queued task (nesting-safe). */\n'
     'void spu_task_slots_block_begin(void)\n'
     '{\n'
     '    if (spu_slots_self_pool && s_slot_block_depth++ == 0) spu_task_slots_block_begin_on(spu_slots_self_pool);\n'
     '}\n'
     'void spu_task_slots_block_end(void)\n'
     '{\n'
     '    if (spu_slots_self_pool && --s_slot_block_depth == 0) spu_task_slots_block_end_on(spu_slots_self_pool);\n'
     '}\n'
     '#endif\n', 1),
    ('    if (spu_task_pool_enabled()) {\n        if (!spu_task_pool_submit(&s_spu_task_pool, &j->pool_item, spu_async_pool_run, j)) {\n',
     '    if (spu_task_slots_enabled()) {\n'
     '        if (!spu_task_slots_submit(&s_spu_slots, &j->slot_item, spu_async_pool_run, j)) {\n'
     '            free(j);\n'
     '            return 0;\n'
     '        }\n'
     '        const unsigned long long n = __atomic_add_fetch(&s_spu_task_pool_tasks, 1, __ATOMIC_RELAXED);\n'
     '        if (n == 1 || n % 2000 == 0) {\n'
     '            pthread_mutex_lock(&s_spu_slots.mu);\n'
     '            fprintf(stderr, "[spu_workload] task pool: tasks=%llu slots=%u direct=%llu queued=%llu overflow=%llu "\n'
     '                    "blocks=%llu spinhits=%llu threads=%u created=%llu\\n", n, s_spu_slots.slots, s_spu_slots.direct,\n'
     '                    s_spu_slots.queued_total, s_spu_slots.overflow, s_spu_slots.blocks, s_spu_slots.spins_hit,\n'
     '                    s_spu_slots.threads, s_spu_slots.created);\n'
     '            pthread_mutex_unlock(&s_spu_slots.mu);\n'
     '        }\n'
     '        return 1;\n'
     '    }\n'
     '    if (spu_task_pool_enabled()) {\n        if (!spu_task_pool_submit(&s_spu_task_pool, &j->pool_item, spu_async_pool_run, j)) {\n', 1),
    ('    spu_serial_release();\n    spu_coh_watch watch;\n',
     '    spu_serial_release();\n'
     '#ifndef _WIN32\n'
     '    spu_task_slots_block_begin();   /* B4S research: the park frees this task\'s run slot */\n'
     '#endif\n'
     '    spu_coh_watch watch;\n', 1),
    ('    spu_serial_acquire();       /* resume: re-take the serial lock */\n',
     '#ifndef _WIN32\n'
     '    spu_task_slots_block_end();\n'
     '#endif\n'
     '    spu_serial_acquire();       /* resume: re-take the serial lock */\n', 1),
])

edit(C, [
    ('    yz_lockstep_block_begin(ctx);          /* release the run token before the OS wait */\n',
     '    yz_lockstep_block_begin(ctx);          /* release the run token before the OS wait */\n'
     '#ifndef _WIN32\n'
     '    { extern void spu_task_slots_block_begin(void); spu_task_slots_block_begin(); }   /* B4S research */\n'
     '#endif\n', 1),
    ('    yz_lockstep_block_end(ctx);            /* rejoin the rotation, reacquire the token */\n',
     '#ifndef _WIN32\n'
     '    { extern void spu_task_slots_block_end(void); spu_task_slots_block_end(); }\n'
     '#endif\n'
     '    yz_lockstep_block_end(ctx);            /* rejoin the rotation, reacquire the token */\n', 1),
])
