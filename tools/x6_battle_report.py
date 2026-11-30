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
flips = int(re.search(r"flips\[[^]]*\]=(\d+)", res).group(1))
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
main_tid = min((t for t in c1 if t != "PROC"), key=int)   # the process's first thread runs ppu_run (PPU main)
rows = [(ms, tid, "main PPU thread" if tid == main_tid else name) for ms, tid, name in rows]
rows.sort(reverse=True)
proc = (c1["PROC"][0] - c0["PROC"][0]) * 1000.0 / hz / max(flips, 1)
print(res.strip())
print("process total: %.1f ms CPU/frame (%.2f cores at the measured fps)" % (proc, proc * flips / 60.0 / 1000.0))
for ms, tid, name in rows[:16]:
    print("%8.2f ms/frame  tid=%s  %s" % (ms, tid, name))
