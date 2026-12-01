#!/usr/bin/env python3
"""Apply research/spu-xfloat to a ps3recomp runtime tree (anchor-based, idempotent).

  apply_spu_xfloat.py ENGINE_ROOT

spu_helpers.h: the SPU_XFLOAT_APPROX_SWITCH block (spu_xfloat_helpers.inc) before the final #endif;
spu_workload.c: the g_spu_xfloat_approx switch and its control-file thread (spu_xfloat_workload.inc) after
spu_async_pool_run. Build the SPU programs that should switch with -DSPU_XFLOAT_APPROX_SWITCH.
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
root = sys.argv[1]
HBLOCK = open(os.path.join(HERE, "spu_xfloat_helpers.inc"), encoding="utf-8").read()
WBLOCK = open(os.path.join(HERE, "spu_xfloat_workload.inc"), encoding="utf-8").read()
CRLF, LF = "\r\n", "\n"


def rw(path, fn):
    s = open(path, encoding="utf-8", newline="").read()
    nl = CRLF if CRLF in s else LF
    s = s.replace(CRLF, LF)
    if "SPU_XFLOAT_APPROX_SWITCH" in s or "g_spu_xfloat_approx" in s:
        print("already applied:", path)
        return
    s = fn(s)
    open(path, "w", encoding="utf-8", newline="").write(s.replace(LF, nl))
    print("edited:", path)


def helpers(s):
    end = "#endif /* SPU_HELPERS_H */"
    k = s.rstrip().rfind(end)
    assert k > 0, "no final #endif in spu_helpers.h"
    return s[:k] + HBLOCK + LF + s[k:]


def workload(s):
    anchor = "static void spu_async_pool_run(void* p) { spu_async_run((spu_async_job*)p); }" + LF
    assert s.count(anchor) == 1, "anchor spu_async_pool_run"
    k = s.index(anchor) + len(anchor)
    # The anchor is inside the POSIX branch of an #ifdef _WIN32 / #else / #endif: close it, add the
    # block (which has its own #ifndef _WIN32), reopen it.
    return s[:k] + "#endif" + LF + WBLOCK + "#if !defined(_WIN32)" + LF + s[k:]


rw(os.path.join(root, "runtime/spu/spu_helpers.h"), helpers)
rw(os.path.join(root, "runtime/spu/spu_workload.c"), workload)
