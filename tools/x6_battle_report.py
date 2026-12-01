#!/usr/bin/env python3
"""Per-thread CPU ms/frame for an x6_battle.sh run (pulled to DIR): cpu0.txt/cpu1.txt snapshots (tid utime stime
comm, in USER_HZ=100 ticks), result.txt (flips in the window) and run.log (PPU thread names from
"[THREAD n] host thread started ... hosttid=T" after "sys_ppu_thread_create tid=n name=...").

Usage: python x6_battle_report.py DIR [HZ]
"""
import os, re, sys

d = sys.argv[1]
hz = int(sys.argv[2]) if len(sys.argv) > 2 else 100


def snap(p):
    out = {}
    for line in open(p, encoding="utf-8", errors="replace"):
        f = line.split()
        if len(f) >= 3 and f[1].isdigit() and f[2].isdigit():
            out[f[0]] = (int(f[1]) + int(f[2]), f[3] if len(f) > 3 else "")
    return out


res = open(os.path.join(d, "result.txt")).read()
flips = int(re.search(r"flips(?:\[[^]]*\])?=(\d+)", res).group(1))
# The window length: result.txt of runs after REVIEW R1 has it; older runs (2026-11-30) divided by a fixed 60 s
# although the window was 68-70 s, so take it from flips.txt (entries 4 and 16, the c0 and c1 points).
m = re.search(r"window=([0-9.]+)s", res)
if m:
    window = float(m.group(1))
else:
    ft = [l.split() for l in open(os.path.join(d, "flips.txt")) if l.strip()]
    window = float(int(ft[15][0]) - int(ft[3][0])) if len(ft) >= 16 else 60.0
c0, c1 = snap(os.path.join(d, "cpu0.txt")), snap(os.path.join(d, "cpu1.txt"))

names, guest = {}, {}
log = open(os.path.join(d, "run.log"), encoding="utf-8", errors="replace").read()
for m in re.finditer(r"sys_ppu_thread_create tid=(\d+) name=\"([^\"]*)\"", log):
    guest[m.group(1)] = m.group(2)
for m in re.finditer(r"\[THREAD (\d+)\] host thread started.*?hosttid=(\d+)", log):
    names[m.group(2)] = "PPU %s %s" % (m.group(1), guest.get(m.group(1), ""))
main_tid = None
pid_line = open(os.path.join(d, "cpu0.txt")).readline()

rows = []
for tid, (t1, comm) in c1.items():
    t0 = c0.get(tid, (0, ""))[0]
    if tid == "PROC":
        continue
    dt = t1 - t0
    if dt > 0:
        rows.append((dt * 1000.0 / hz / max(flips, 1), tid, names.get(tid, comm)))
# The main thread (ppu_run) is the one whose tid is the pid. Not the lowest tid: Android's tids wrap at 32768
# (REVIEW R2). The pid is in x6_battle_<TAG>.out ("pid=N t0=..."), else the run.log's first thread line.
main_tid = None
for f in os.listdir(d):
    if f.startswith("x6_battle") and f.endswith(".out"):
        mm = re.search(r"pid=(\d+)", open(os.path.join(d, f)).read())
        if mm: main_tid = mm.group(1)
if main_tid is None:
    main_tid = min((t for t in c1 if t != "PROC"), key=int)
    print("warning: no pid= line; guessing the lowest tid as main")
rows = [(ms, tid, "main PPU thread" if tid == main_tid else name) for ms, tid, name in rows]
rows.sort(reverse=True)
proc = (c1["PROC"][0] - c0["PROC"][0]) * 1000.0 / hz / max(flips, 1)
print(res.strip())
print("window %.1f s, fps %.2f" % (window, flips / window))
print("process total: %.1f ms CPU/frame (%.2f cores at the measured fps)" % (proc, proc * flips / window / 1000.0))
for ms, tid, name in rows[:16]:
    print("%8.2f ms/frame  tid=%s  %s" % (ms, tid, name))
