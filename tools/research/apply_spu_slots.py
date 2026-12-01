#!/usr/bin/env python3
"""Wire runtime/spu/spu_task_slots.h into a ps3recomp runtime tree (research/spu-slots).

  apply_spu_slots.py ENGINE_ROOT

Anchor-based, so the same edit applies to the merged engine and to the older 2026-11-26 tree used for the
local A/B. Idempotent. Copies spu_task_slots.h (from spu_task_slots.h.inc next to this script, unless the
tree has it) and edits:
  spu_workload.c: a spu_slot_item in spu_async_job; spu_slots_workload_defs.inc (the scheduler instance,
                  its switch and CTL thread, spu_task_slots_block_begin/end) after spu_async_pool_run;
                  spu_slots_dispatch.inc in front of the task pool in spu_workload_dispatch_async; slot
                  release around the WAIT_SIGNAL park.
  spu_channels.c: slot release around spu_ch_wait's OS wait.
"""
import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
root = sys.argv[1]
W = os.path.join(root, "runtime/spu/spu_workload.c")
C = os.path.join(root, "runtime/spu/spu_channels.c")
H = os.path.join(root, "runtime/spu/spu_task_slots.h")
CRLF, LF = "\r\n", "\n"
DEFS = open(os.path.join(HERE, "spu_slots_workload_defs.inc"), encoding="utf-8").read()
DISPATCH = open(os.path.join(HERE, "spu_slots_dispatch.inc"), encoding="utf-8").read()

if not os.path.exists(H) or os.environ.get("SLOTS_HEADER_REPLACE"):
    src = os.path.join(HERE, "spu_task_slots.h.inc")
    if os.path.exists(src):
        shutil.copyfile(src, H)
        print("copied:", H)


def edit(path, pairs):
    s = open(path, encoding="utf-8", newline="").read()
    nl = CRLF if CRLF in s else LF
    s = s.replace(CRLF, LF)
    if "spu_task_slots" in s:
        print("already applied:", path)
        return
    for old, new, count in pairs:
        n = s.count(old)
        if n != count:
            raise SystemExit("%s: anchor found %d times (want %d): %r" % (path, n, count, old[:70]))
        s = s.replace(old, new)
    open(path, "w", encoding="utf-8", newline="").write(s.replace(LF, nl))
    print("edited:", path)


POOL_INC = '#include "spu_task_pool.h"              /* PS3RECOMP_SPU_TASK_POOL */' + LF
POOL_ITEM = "    spu_task_pool_item  pool_item;    /* PS3RECOMP_SPU_TASK_POOL hand-off */" + LF
POOL_RUN = "static void spu_async_pool_run(void* p) { spu_async_run((spu_async_job*)p); }" + LF + "#endif" + LF
POOL_SUBMIT = ("    if (spu_task_pool_enabled()) {" + LF +
               "        if (!spu_task_pool_submit(&s_spu_task_pool, &j->pool_item, spu_async_pool_run, j)) {" + LF)
PARK0 = "    spu_serial_release();" + LF + "    spu_coh_watch watch;" + LF
PARK1 = "    spu_serial_acquire();       /* resume: re-take the serial lock */" + LF

edit(W, [
    (POOL_INC, POOL_INC + '#include "spu_task_slots.h"             /* PS3RECOMP_SPU_TASK_SLOTS (B4S research) */' + LF, 1),
    (POOL_ITEM, POOL_ITEM + "#ifndef _WIN32" + LF + "    spu_slot_item       slot_item;    /* PS3RECOMP_SPU_TASK_SLOTS hand-off */" + LF +
     "#endif" + LF, 1),
    (POOL_RUN, POOL_RUN.replace("#endif" + LF, "") + DEFS + "#endif" + LF, 1),
    (POOL_SUBMIT, DISPATCH + POOL_SUBMIT, 1),
    (PARK0, "    spu_serial_release();" + LF + "#ifndef _WIN32" + LF +
     "    spu_task_slots_block_begin();   /* B4S research: the park frees this task's run slot */" + LF +
     "#endif" + LF + "    spu_coh_watch watch;" + LF, 1),
    (PARK1, "#ifndef _WIN32" + LF + "    spu_task_slots_block_end();" + LF + "#endif" + LF + PARK1, 1),
])

edit(C, [
    ("    yz_lockstep_block_begin(ctx);          /* release the run token before the OS wait */" + LF,
     "    yz_lockstep_block_begin(ctx);          /* release the run token before the OS wait */" + LF +
     "#ifndef _WIN32" + LF +
     "    { extern void spu_task_slots_block_begin(void); spu_task_slots_block_begin(); }   /* B4S research */" + LF +
     "#endif" + LF, 1),
    ("    yz_lockstep_block_end(ctx);            /* rejoin the rotation, reacquire the token */" + LF,
     "#ifndef _WIN32" + LF +
     "    { extern void spu_task_slots_block_end(void); spu_task_slots_block_end(); }" + LF +
     "#endif" + LF +
     "    yz_lockstep_block_end(ctx);            /* rejoin the rotation, reacquire the token */" + LF, 1),
])
