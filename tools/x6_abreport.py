#!/usr/bin/env python3
"""Per-segment report for an x6_abrun.sh run pulled to the PC (review R19/R24).

  x6_abreport.py OUT_DIR [HZ]          OUT_DIR = .../run/ab_TAG pulled with adb (contains pid and seg*/)

Per segment: fps over the measured window; CPU ms/frame of the main thread, the SPU slots/pool, nativeFiber,
the MultiStream audio (a "raw spu" thread, or on the merged tree the one spupool thread its long-lived task keeps)
and the RSX frame thread, by thread name (research/thread-names); the
process; A55 (cpu0-3) and A78 (cpu4-7) busy %; main's run-queue wait; SPU tasks per frame (from the slot
scheduler's own counter when slots run, else the log counter, granularity 2000 tasks); valve per frame, mean
and max queue wait (the histogram's top bucket) and waits >= 16 ms per frame; audio blocks/s, blocks with data
(real time 187.5) and the longest run of empty blocks; direct reclaim; the cpu4/7 clock (mean cur, and a flag when the cap changed inside the segment); INVALID
segments (FIFO resync, no flips, < 50 % of the flips of the previous valid segment with the same mode and mask) are
shown and left out of the fits.
Then, per CPU mask and xfloat mode, the audio invariant (blocks/s WITH DATA averaged over the valid segments >= 98 %
of 187.5, review R23)
and time-term fits (value = a + b*segment + c*factor) for slots vs pool and approx vs exact.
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
        out[tid] = dict(comm=comm, ut=int(f[11]), st=int(f[12]), cpu=int(f[36]))
    return out


def sched_lines(p):
    out = {}
    if os.path.exists(p):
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
            out[int(f[0][3:])] = (sum(v), v[3] + (v[4] if len(v) > 4 else 0))
    return out


def vm_lines(p):
    return {l.split()[0]: int(l.split()[1]) for l in open(p) if len(l.split()) == 2}


def category(comm, tid, main):
    if tid == main or comm == "ppu main":
        return "main"
    if comm.startswith("spuslot") or comm == "spupool":
        return "spu"
    if comm.startswith("ppu nativeFib"):
        return "fiber"
    if comm == "raw spu":
        return "audio"
    if comm == "rsx frame":
        return "rsx"
    if comm.startswith("ppu "):
        return "ppu"
    return "other"


def solve(A, b):
    """Gauss-Jordan with partial pivoting; returns (x, inverse) or None when singular."""
    n = len(A)
    M = [list(A[i]) + [b[i]] + [1.0 if j == i else 0.0 for j in range(n)] for i in range(n)]
    for c in range(n):
        piv = max(range(c, n), key=lambda r: abs(M[r][c]))
        if abs(M[piv][c]) < 1e-12:
            return None
        M[c], M[piv] = M[piv], M[c]
        f = M[c][c]
        M[c] = [v / f for v in M[c]]
        for r in range(n):
            if r != c and M[r][c]:
                g = M[r][c]
                M[r] = [v - g * w for v, w in zip(M[r], M[c])]
    return [M[i][n] for i in range(n)], [M[i][n + 1:] for i in range(n)]


def ols(rows):
    """rows: (segment, factor, y) or (segment, factor, covariate, y). Fits y = a + b*segment + c*factor [+ d*cov];
    returns (c, se(c), b, n) or None."""
    n = len(rows)
    if n == 0:
        return None
    k = 3 if len(rows[0]) == 3 else 4
    if n < k + 1 or len(set(r[1] for r in rows)) < 2:
        return None
    X = [[1.0, float(r[0]), float(r[1])] + ([float(r[2])] if k == 4 else []) for r in rows]
    y = [r[-1] for r in rows]
    A = [[sum(X[q][i] * X[q][j] for q in range(n)) for j in range(k)] for i in range(k)]
    rhs = [sum(X[q][i] * y[q] for q in range(n)) for i in range(k)]
    sol = solve(A, rhs)
    if sol is None:
        return None
    beta, inv = sol
    res = [y[q] - sum(beta[i] * X[q][i] for i in range(k)) for q in range(n)]
    s2 = sum(v * v for v in res) / (n - k)
    return beta[2], (s2 * inv[2][2]) ** 0.5 if inv[2][2] > 0 else float("nan"), beta[1], n


pidf = os.path.join(d, "pid")
if not os.path.exists(pidf):
    sys.exit("no %s: the run did not record the game's pid (the main thread); refusing to guess (review R2)" % pidf)
main = open(pidf).read().strip()
audio = [kv(l) for l in open(os.path.join(d, "audio_stats.txt"))] if os.path.exists(os.path.join(d, "audio_stats.txt")) else []
freq = []
if os.path.exists(os.path.join(d, "freq.txt")):
    for l in open(os.path.join(d, "freq.txt")):
        f = l.split()
        try:
            c4 = f[2].split("=")[1].split("/"); c7 = f[3].split("=")[1].split("/")
            freq.append((float(f[0]), int(c4[0]), int(c4[1]), int(c7[0]), int(c7[1])))
        except (IndexError, ValueError):
            pass
if os.path.exists(os.path.join(d, "cgroup.txt")):
    print("cgroup/cpuset: " + " | ".join(l.strip() for l in open(os.path.join(d, "cgroup.txt")) if l.strip())[:300])

hdr = ("segment", "fps", "proc", "sys", "main", "m.rqw", "spu", "fiber", "audio", "rsx", "A55%", "A78%", "t/f",
       "ovf/f", "qw.mean", "qw.max", "qw16/f", "aud.b/s", "aud.nz/s", "0run", "ms/blk", "dscan", "c4MHz", "cap")
print("%-22s %6s %6s %5s %6s %6s %6s %6s %6s %5s %5s %5s %6s %6s %7s %7s %7s %7s %8s %5s %6s %6s %6s %4s" % hdr)
segs = []
for seg in sorted(x for x in os.listdir(d) if x.startswith("seg")):
    S = os.path.join(d, seg)
    if not os.path.exists(os.path.join(S, "task1")):
        continue
    info = {}
    for line in open(os.path.join(S, "info")):
        info.update(kv(line))
    u0, u1, c0, c1 = float(info["u0"]), float(info["u1"]), int(info["c0"]), int(info["c1"])
    flips = c1 - c0
    inval = open(os.path.join(S, "INVALID")).read().strip() if os.path.exists(os.path.join(S, "INVALID")) else ""
    if flips <= 0:
        print("%-22s INVALID (%s)" % (seg[:22], inval or "no flips"))
        continue
    fps = flips / (u1 - u0)
    k = 1000.0 / HZ / flips
    t0, t1 = stat_lines(os.path.join(S, "task0")), stat_lines(os.path.join(S, "task1"))
    s0, s1 = sched_lines(os.path.join(S, "sched0")), sched_lines(os.path.join(S, "sched1"))
    cats, psys, pool_ms = {}, 0.0, []
    for tid, b in t1.items():
        a = t0.get(tid, dict(ut=0, st=0))
        ms = ((b["ut"] - a["ut"]) + (b["st"] - a["st"])) * k
        psys += (b["st"] - a["st"]) * k
        c = category(b["comm"], tid, main)
        cats[c] = cats.get(c, 0.0) + ms
        if b["comm"] == "spupool":
            pool_ms.append(ms)
    # On the merged tree the MultiStream audio task is long-lived and keeps one spupool thread for itself (the
    # x6smoke run: 12.6-16 ms/frame against <= 3.3 for every other pool or slot thread). Count that thread as
    # "audio" when it is clearly apart from the rest.
    pool_ms.sort(reverse=True)
    if pool_ms and pool_ms[0] > 1.0 and (len(pool_ms) == 1 or pool_ms[0] > 3.0 * pool_ms[1]):
        cats["spu"] -= pool_ms[0]
        cats["audio"] = cats.get("audio", 0.0) + pool_ms[0]
    proc = sum(cats.values())
    mrq = (s1.get(main, (0, 0))[1] - s0.get(main, (0, 0))[1]) / 1e6 / flips if main in s1 else float("nan")
    cp0, cp1 = cpu_lines(os.path.join(S, "cpu0")), cpu_lines(os.path.join(S, "cpu1"))

    def busy(cpus):
        tot = sum(cp1[c][0] - cp0[c][0] for c in cpus if c in cp1 and c in cp0)
        idle = sum(cp1[c][1] - cp0[c][1] for c in cpus if c in cp1 and c in cp0)
        return 100.0 * (tot - idle) / tot if tot else float("nan")

    tpf, ovf, qmean, qmax, q16 = float("nan"), float("nan"), float("nan"), "-", float("nan")
    a = b = {}
    if os.path.exists(os.path.join(S, "slots0")) and os.path.exists(os.path.join(S, "slots1")):
        a, b = kv(open(os.path.join(S, "slots0")).read()), kv(open(os.path.join(S, "slots1")).read())
        if not all(k in a and k in b for k in ("overflow", "tasks", "queued", "qwait_us_total")):
            a = b = {}                           # a stats file caught half-written or from an older build: no slots columns
    if a:
        ovf = (int(b["overflow"]) - int(a["overflow"])) / flips
        dt = int(b["tasks"]) - int(a["tasks"])
        if dt > 0:
            tpf = dt / flips                     # the slot scheduler's own count: exact, slots mode only
        dq = int(b["queued"]) - int(a["queued"])
        if dq > 0:
            qmean = (int(b["qwait_us_total"]) - int(a["qwait_us_total"])) / dq / 1000.0
        if "qwait_hist" in b and "qwait_hist" in a:
            hb = [int(x) for x in b["qwait_hist"].split(",")]; ha = [int(x) for x in a["qwait_hist"].split(",")]
            dh = [x - y for x, y in zip(hb, ha)]
            lims = ["<1", "<2", "<4", "<8", "<16", "<32", "<64", ">=64"]
            top = max((i for i, v in enumerate(dh) if v > 0), default=None)
            qmax = lims[top] if top is not None else "-"
            q16 = sum(dh[5:]) / flips             # queue waits >= 16 ms (a frame or more) per frame
    if tpf != tpf:
        k0 = open(os.path.join(S, "tasks0")).read().strip(); k1 = open(os.path.join(S, "tasks1")).read().strip()
        if k0.isdigit() and k1.isdigit():
            tpf = (int(k1) - int(k0)) / flips    # log counter: +-2000 tasks granularity
    rows = [r for r in audio if "t" in r and u0 + 1 <= float(r["t"]) <= u1]
    ab = sum(int(r["blocks"]) for r in rows) / len(rows) if rows else float("nan")
    anz = sum(int(r["nz_blocks"]) for r in rows) / len(rows) if rows else float("nan")
    zrun = max((int(r.get("zero_run_max", 0)) for r in rows), default=-1)   # longest run of empty blocks (R23)
    # the audio thread's CPU per filled block (review R33): real time needs <= ~4.3 ms per block (80 % of a core)
    mpb = cats.get("audio", 0.0) * fps / anz if anz == anz and anz > 0 and cats.get("audio", 0.0) > 0 else float("nan")
    v0, v1 = vm_lines(os.path.join(S, "vmstat0")), vm_lines(os.path.join(S, "vmstat1"))
    dscan = sum(v1.get(x, 0) - v0.get(x, 0) for x in v1 if x.startswith("pgscan_direct"))
    fr = [f for f in freq if u0 <= f[0] <= u1]
    c4 = sum(f[1] for f in fr) / len(fr) / 1000.0 if fr else float("nan")
    capchg = "CHG" if fr and (len(set(f[2] for f in fr)) > 1 or len(set(f[4] for f in fr)) > 1) else "ok"
    print("%-22s %6.2f %6.1f %5.1f %6.1f %6.2f %6.1f %6.1f %6.1f %5.1f %5.0f %5.0f %6.1f %6.3f %7.1f %7s %7.4f %7.1f %8.1f %5d %6.2f %6d %6.0f %4s%s" % (
        seg[:22], fps, proc, psys, cats.get("main", 0), mrq, cats.get("spu", 0), cats.get("fiber", 0), cats.get("audio", 0),
        cats.get("rsx", 0), busy(range(0, 4)), busy(range(4, 8)), tpf, ovf, qmean, qmax, q16, ab, anz, zrun, mpb, dscan, c4, capchg,
        "  INVALID (%s)" % inval if inval else ""))
    m = re.match(r"seg(\d+)_m(\d+)_c([0-9a-fA-F]+)_x(\d)", seg)
    if m and not inval:
        segs.append((int(m.group(1)), int(m.group(2)), m.group(3), int(m.group(4)), fps, proc, anz, ab, capchg, c4, mpb))
print("(ms CPU per frame; m.rqw = main run-queue wait ms/frame; t/f = SPU tasks/frame; ovf/f = slot valve per frame;\n"
      " qw = queue wait ms (mean, and the top histogram bucket = the segment max to 2x; qw16/f = waits >= 16 ms per frame); aud = audio port blocks/s, real time 187.5; dscan =\n"
      " direct-reclaim pages; c4MHz = mean cpu4 clock; cap CHG = the cpu4/7 cap changed inside the segment)")
for mask in sorted(set(s[2] for s in segs)):
    # blocks WITH DATA (nz): the port consumes 187.5 blocks/s regardless and the firmware clears each one after
    # use, so a block the game did not fill in time arrives empty (review R23; x6smoke: exact 61-83 %)
    for xf in sorted(set(s[3] for s in segs if s[2] == mask)):
        v = [s[6] for s in segs if s[2] == mask and s[3] == xf and s[6] == s[6]]
        if v:
            m = sum(v) / len(v)
            print("audio invariant, mask %s, xfloat %d: %.1f blocks/s with data averaged over %d valid segments = %.1f %% "
                  "of 187.5 -> %s (lowest segment %.1f)" % (mask, xf, m, len(v), 100.0 * m / 187.5,
                                                         "ok" if m >= 0.98 * 187.5 else "FAIL (< 98 %)", min(v)))
if freq:
    cur = sum(f[1] for f in freq) / len(freq) / 1000.0
    mx = sum(f[2] for f in freq) / len(freq) / 1000.0
    print("cpu4 clock over the run (5-s samples, time-weighted): mean cur %.0f MHz, mean max %.0f MHz, max from %.0f to %.0f"
          % (cur, mx, freq[0][2] / 1000.0, freq[-1][2] / 1000.0))
configs = set((x[1], x[2], x[3]) for x in segs)
if len(configs) == 1 and segs:
    print("single-config run (%d valid segment(s)): CHG is information here, not a reason to drop (review R28.3)"
          % len(segs))
    for x in segs:
        print("  seg %d: fps %.2f, process %.1f ms/frame, audio %.1f blocks/s with data (%.1f %%), %.2f ms per block, "
              "cpu4 %.0f MHz, cap %s" % (x[0], x[4], x[5], x[6], 100.0 * x[6] / 187.5, x[10], x[9], x[8]))
        if x[6] == x[6] and x[6] < 0.98 * 187.5:
            print("  -> audio below 98 %%: the fps is an upper bound only, and the audio DSP must become about %.1fx "
                  "cheaper (%.2f / 4.3 ms per block) for real time (review R33)" % (x[10] / 4.3, x[10]))
print("\nTime-term fits (INVALID left out; CHG segments dropped, then refitted with the cpu4 clock as a covariate):")
comparisons = (
    ("6 slots vs pool (exact)", lambda x: x[1] in (0, 6) and x[3] == 0, lambda x: 1 if x[1] == 6 else 0),
    ("4 vs 6 slots (exact)", lambda x: x[1] in (4, 6) and x[3] == 0, lambda x: 1 if x[1] == 4 else 0),
    ("approx vs exact (6 slots)", lambda x: x[1] == 6, lambda x: x[3]),
)
for mask in sorted(set(x[2] for x in segs)):
    for name, sel, fac in comparisons:
        rows = [x for x in segs if x[2] == mask and sel(x)]
        if len(set(fac(x) for x in rows)) < 2:
            continue
        ok = [x for x in rows if x[8] != "CHG"]
        print("mask %-4s %-26s %d segments, %d dropped for CHG" % (mask, name, len(rows), len(rows) - len(ok)))
        for label, idx in (("fps", 4), ("proc ms/frame", 5), ("audio blocks/s", 7), ("audio nz/s", 6)):
            r = ols([(x[0], fac(x), x[idx]) for x in ok if x[idx] == x[idx]])
            if r:
                print("   %-14s effect %+7.2f (se %.2f, t %+.1f), drift %+.2f/segment, n=%d"
                      % (label, r[0], r[1], r[0] / r[1] if r[1] else float("nan"), r[2], r[3]))
            if len(ok) < len(rows):
                r = ols([(x[0], fac(x), x[9], x[idx]) for x in rows if x[idx] == x[idx] and x[9] == x[9]])
                if r:
                    print("   %-14s effect %+7.2f (se %.2f, t %+.1f), all segments with the clock covariate, n=%d"
                          % (label, r[0], r[1], r[0] / r[1] if r[1] else float("nan"), r[3]))
