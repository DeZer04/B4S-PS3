#!/usr/bin/env python3
"""Per-segment report for an x6_abrun.sh run pulled to the PC (review R19).

  x6_abreport.py OUT_DIR [HZ]          OUT_DIR = .../run/ab_TAG pulled with adb (contains seg*/)

Per segment: fps over the measured window; CPU ms/frame (user, sys) for the main thread, the slot workers /
pool, the nativeFiber PPU thread, the busiest unnamed thread (the MultiStream raw SPU) and the process;
per-cluster CPU busy fraction (cpu0-3 A55, cpu4-7 A78) from /proc/stat; run-queue wait of main; SPU tasks
per frame; slot valve (overflow) and blocking-release counts per frame; audio blocks/s and blocks with data
per second (real time = 187.5); vmstat deltas (direct reclaim, swap). The main thread is the pid in the
driver's .out (or the lowest tid of the first snapshot that matches the run.log's first thread).
"""
import os
import re
import sys

d = sys.argv[1]
HZ = int(sys.argv[2]) if len(sys.argv) > 2 else 100


def kv(s):
    return dict(p.split("=", 1) for p in s.split() if "=" in p)


def stat_lines(p):
    out = {}
    for line in open(p, errors="replace"):
        line = line.strip()
        if not line or ")" not in line:
            continue
        tid = line.split(" ", 1)[0]
        comm = line[line.index("(") + 1:line.rindex(")")]
        f = line[line.rindex(")") + 2:].split()
        # f[0] = state (field 3); utime=14 stime=15 minflt=10 majflt=12 processor=39 -> index - 3
        out[tid] = dict(comm=comm, ut=int(f[11]), st=int(f[12]), minf=int(f[7]), majf=int(f[9]), cpu=int(f[36]))
    return out


def sched_lines(p):
    out = {}
    if not os.path.exists(p):
        return out
    for line in open(p, errors="replace"):
        m = re.match(r".*/task/(\d+)/schedstat:(\d+) (\d+)", line)
        if m:
            out[m.group(1)] = (int(m.group(2)), int(m.group(3)))
    return out


def cpu_lines(p):
    out = {}
    for line in open(p):
        f = line.split()
        if f[0].startswith("cpu") and f[0] != "cpu":
            v = [int(x) for x in f[1:]]
            out[int(f[0][3:])] = (sum(v), v[3] + (v[4] if len(v) > 4 else 0))   # total, idle+iowait
    return out


def vm_lines(p):
    return {l.split()[0]: int(l.split()[1]) for l in open(p) if len(l.split()) == 2}


pid = None
outs = [os.path.join(d, "..", f) for f in os.listdir(os.path.join(d, "..")) if f.startswith("x6_ab") and f.endswith(".out")]
for o in outs:
    m = re.search(r"pid=(\d+)", open(o).read())
    if m:
        pid = m.group(1)
log = open(os.path.join(d, "run.log"), errors="replace").read() if os.path.exists(os.path.join(d, "run.log")) else ""
names = {}
guest = dict(re.findall(r'sys_ppu_thread_create tid=(\d+) name="([^"]*)"', log))
for g, t in re.findall(r"\[THREAD (\d+)\] host thread started.*?hosttid=(\d+)", log):
    names[t] = guest.get(g, "ppu" + g)
audio = [kv(l) for l in open(os.path.join(d, "audio_stats.txt"))] if os.path.exists(os.path.join(d, "audio_stats.txt")) else []

print("%-22s %6s %6s %6s %6s %6s %6s %6s %5s %5s %6s %6s %6s %7s %7s %6s" % (
    "segment", "fps", "proc", "sys", "main", "m.rqw", "slots", "fiber", "aud", "A55%", "A78%", "t/f", "ovf/f", "aud.b/s",
    "aud.nz/s", "dscan"))
for seg in sorted(x for x in os.listdir(d) if x.startswith("seg")):
    S = os.path.join(d, seg)
    if not os.path.exists(os.path.join(S, "task1")):
        continue
    info = {}
    for line in open(os.path.join(S, "info")):
        info.update(kv(line))
    u0, u1, c0, c1 = float(info["u0"]), float(info["u1"]), int(info["c0"]), int(info["c1"])
    flips = max(c1 - c0, 1)
    fps = flips / (u1 - u0)
    k = 1000.0 / HZ / flips
    t0, t1 = stat_lines(os.path.join(S, "task0")), stat_lines(os.path.join(S, "task1"))
    s0, s1 = sched_lines(os.path.join(S, "sched0")), sched_lines(os.path.join(S, "sched1"))
    main = pid or min(t1, key=int)
    cats = {}
    for tid, b in t1.items():
        a = t0.get(tid, dict(ut=0, st=0))
        ms = ((b["ut"] - a["ut"]) + (b["st"] - a["st"])) * k
        sysms = (b["st"] - a["st"]) * k
        if tid == main:
            c = "main"
        elif b["comm"].startswith("spuslot") or (tid not in names and b["comm"] in ("MyGameRecomp",) and 0.3 < ms < 8):
            c = "slots"
        elif "nativeFiber" in names.get(tid, ""):
            c = "fiber"
        elif tid in names:
            c = "ppu"
        else:
            c = "other"
        x = cats.setdefault(c, [0.0, 0.0, []])
        x[0] += ms; x[1] += sysms; x[2].append((ms, tid))
    others = sorted(cats.get("other", [0, 0, []])[2], reverse=True)
    aud = others[0][0] if others else 0.0     # the busiest unnamed thread: the MultiStream raw SPU
    proc = sum(v[0] for v in cats.values()); psys = sum(v[1] for v in cats.values())
    mrq = (s1.get(main, (0, 0))[1] - s0.get(main, (0, 0))[1]) / 1e6 / flips if main in s1 else float("nan")
    cp0, cp1 = cpu_lines(os.path.join(S, "cpu0")), cpu_lines(os.path.join(S, "cpu1"))
    def busy(cpus):
        tot = sum(cp1[c][0] - cp0[c][0] for c in cpus if c in cp1 and c in cp0)
        idle = sum(cp1[c][1] - cp0[c][1] for c in cpus if c in cp1 and c in cp0)
        return 100.0 * (tot - idle) / tot if tot else float("nan")
    k0 = open(os.path.join(S, "tasks0")).read().strip(); k1 = open(os.path.join(S, "tasks1")).read().strip()
    tpf = (int(k1) - int(k0)) / flips if k0.isdigit() and k1.isdigit() else float("nan")
    ovf = float("nan")
    if os.path.exists(os.path.join(S, "slots0")) and os.path.exists(os.path.join(S, "slots1")):
        a, b = kv(open(os.path.join(S, "slots0")).read()), kv(open(os.path.join(S, "slots1")).read())
        ovf = (int(b["overflow"]) - int(a["overflow"])) / flips
    rows = [r for r in audio if "t" in r and u0 + 1 <= float(r["t"]) <= u1]
    ab = sum(int(r["blocks"]) for r in rows) / len(rows) if rows else float("nan")
    anz = sum(int(r["nz_blocks"]) for r in rows) / len(rows) if rows else float("nan")
    v0, v1 = vm_lines(os.path.join(S, "vmstat0")), vm_lines(os.path.join(S, "vmstat1"))
    dscan = sum(v1.get(x, 0) - v0.get(x, 0) for x in v1 if x.startswith("pgscan_direct"))
    print("%-22s %6.2f %6.1f %6.1f %6.1f %6.2f %6.1f %6.1f %5.1f %5.0f %6.0f %6.1f %6.3f %7.1f %7.1f %6d" % (
        seg[:22], fps, proc, psys, cats.get("main", [0])[0], mrq, cats.get("slots", [0])[0], cats.get("fiber", [0])[0], aud,
        busy(range(0, 4)), busy(range(4, 8)), tpf, ovf, ab, anz, dscan))
print("(ms CPU per frame; m.rqw = main run-queue wait ms/frame; A55%/A78% = cluster busy; t/f = SPU tasks/frame; "
      "ovf/f = slot valve per frame; aud = audio port blocks/s, real time 187.5; dscan = direct-reclaim pages)")
