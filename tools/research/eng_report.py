#!/usr/bin/env python3
"""Per-thread and per-category report for an eng_battle.sh run dir (or several, for an A/B summary).

  eng_report.py RUN_DIR             one run: categories and the top threads
  eng_report.py --ab DIR... -- DIR...   median/min/max of the key numbers for arm A and arm B

Snapshot line: tid utime stime minflt majflt last_cpu vol invol run_ns wait_ns comm (ticks, counts, ns).
Snapshots with a "STATFMT 2" line parse /proc/*/stat after the last ')'. Older snapshots split it on blanks,
which shifts every field when a thread name has a space (research/thread-names: "ppu main", "rsx frame"); for
those, when such names are present, CPU comes from schedstat's run time (exact, but no user/sys split) and the
report says so (review R34).
Thread categories come from run.log ("[THREAD n] host thread started ... hosttid=T") and the PPU thread
names, from comm when the engine names its threads, and else from the per-thread CPU shape (the SPURS pool
threads are the many similar ones that are not PPU threads). Main = the thread whose tid is the pid.
"""
import gzip, os, re, statistics, sys

HZ = os.sysconf("SC_CLK_TCK") if hasattr(os, "sysconf") else 100


STATFMT = {}   # snapshot path -> 2 (parsed after the last ')') or 1 (blank split)


def snap(p):
    up, proc, th = 0.0, None, {}
    STATFMT[p] = 1
    for line in open(p, errors="replace"):
        f = line.split()
        if not f:
            continue
        if f[0] == "STATFMT":
            STATFMT[p] = int(f[1])
        elif f[0] == "UPTIME":
            up = float(f[1])
        elif f[0] == "PROC":
            proc = [int(x) for x in f[1:5]]
        elif len(f) >= 10 and f[1].isdigit():
            th[f[0]] = dict(ut=int(f[1]), st=int(f[2]), minf=int(f[3]), majf=int(f[4]), cpu=int(f[5]),
                            vol=int(f[6]), inv=int(f[7]), run=int(f[8]), wait=int(f[9]),
                            comm=f[10] if len(f) > 10 else "")
    return up, proc, th


def run_info(d):
    res = open(os.path.join(d, "result.txt")).read()
    flips = int(re.search(r"flips=(\d+)", res).group(1))
    fps = float(re.search(r"fps=([0-9.]+)", res).group(1))
    pid = re.search(r"pid=(\d+)", open(os.path.join(d, "info.txt")).read()).group(1)
    names = {}
    logp = os.path.join(d, "run.log.gz")
    if not os.path.exists(logp):
        logp = os.path.join(d, "..", "run.log.gz")   # eng_abrun.sh segments share the run's log
    log = gzip.open(logp, "rt", errors="replace").read() if os.path.exists(logp) else ""
    guest = dict(re.findall(r'sys_ppu_thread_create tid=(\d+) name="([^"]*)"', log))
    for g, t in re.findall(r"\[THREAD (\d+)\] host thread started.*?hosttid=(\d+)", log):
        names[t] = "ppu%s:%s" % (g, guest.get(g, "").replace(" ", "_"))
    # tasks per frame inside the battle: pool reports every 2000 tasks; count flips between reports
    tpf = []
    fl, seen = 0, 0
    for line in log.splitlines():
        if "task pool: tasks=" in line:
            if seen and fl:
                tpf.append(2000.0 / fl)
            seen, fl = 1, 0
        elif "SetPrepareFlip" in line:
            fl += 1
    tp = os.path.join(d, "tasks.txt")   # eng_abrun.sh: the task counter at both ends of the segment
    if os.path.exists(tp):
        k = open(tp).read().split()
        if len(k) == 2 and k[0].isdigit() and k[1].isdigit():
            return flips, fps, pid, names, (int(k[1]) - int(k[0])) / float(flips)
    return flips, fps, pid, names, (statistics.median(tpf[-8:]) if tpf else 0.0)


def analyse(d):
    flips, fps, pid, names, tpf = run_info(d)
    u0, p0, t0 = snap(os.path.join(d, "cpu0.txt"))
    u1, p1, t1 = snap(os.path.join(d, "cpu1.txt"))
    k = 1000.0 / HZ / flips
    spaced = any(c["comm"].startswith(("ppu_", "rsx_", "raw_")) for c in t1.values())
    schedcpu = STATFMT.get(os.path.join(d, "cpu1.txt"), 1) < 2 and spaced
    if schedcpu:   # blank-split stat lines with spaced names are wrong: use schedstat run time, all as "user"
        for t in (t0, t1):
            for c in t.values():
                c["ut"], c["st"] = c["run"] * HZ / 1e9, 0
        p0 = [sum(c["ut"] for c in t0.values()), 0, p0[2] if p0 else 0, 0]
        p1 = [sum(c["ut"] for c in t1.values()), 0, p1[2] if p1 else 0, 0]
    rows = []
    for tid, b in t1.items():
        a = t0.get(tid, dict(ut=0, st=0, minf=0, majf=0, vol=0, inv=0, run=0, wait=0))
        r = dict(tid=tid, ut=(b["ut"] - a["ut"]) * k, st=(b["st"] - a["st"]) * k,
                 minf=(b["minf"] - a["minf"]) / flips, majf=(b["majf"] - a["majf"]) / flips,
                 vol=(b["vol"] - a["vol"]) / flips, inv=(b["inv"] - a["inv"]) / flips,
                 run=(b["run"] - a["run"]) / 1e6 / flips, wait=(b["wait"] - a["wait"]) / 1e6 / flips,
                 comm=b["comm"])
        r["tot"] = r["ut"] + r["st"]
        if tid == pid:
            r["cat"] = "main"
        elif tid in names:
            r["cat"] = names[tid]
        elif r["comm"].startswith(("spupool", "spuslot")):
            r["cat"] = "pool"
        elif r["comm"] and r["comm"] not in ("MyGameRecomp", t1.get(pid, {}).get("comm", "MyGameRecomp")):
            r["cat"] = r["comm"]
        else:
            r["cat"] = "?"
        rows.append(r)
    # unnamed threads: the pool is the large group of similar unnamed threads
    unn = [r for r in rows if r["cat"] == "?"]
    if len(unn) > 8:
        med = statistics.median(r["tot"] for r in unn if r["tot"] > 0.01) if any(r["tot"] > 0.01 for r in unn) else 0
        for r in unn:
            if med and 0.3 * med <= r["tot"] <= 3 * med:
                r["cat"] = "pool"
    for r in rows:
        if r["cat"] == "?":
            r["cat"] = "host:%s" % r["tid"] if r["tot"] >= 1.0 else "other"
    cats = {}
    for r in rows:
        c = cats.setdefault(r["cat"], dict(n=0, ut=0, st=0, minf=0, majf=0, vol=0, inv=0, wait=0))
        c["n"] += 1
        for key in ("ut", "st", "minf", "majf", "vol", "inv", "wait"):
            c[key] += r[key]
    proc = dict(ut=(p1[0] - p0[0]) * k, st=(p1[1] - p0[1]) * k, minf=(p1[2] - p0[2]) / flips)
    return dict(dir=d, fps=fps, flips=flips, tpf=tpf, proc=proc, cats=cats, rows=rows, schedcpu=schedcpu)


def show(x):
    p = x["proc"]
    print("%s: fps %.2f  flips %d  tasks/frame %.1f" % (os.path.basename(x["dir"].rstrip("/")), x["fps"], x["flips"], x["tpf"]))
    print("process: user %.1f + sys %.1f = %.1f ms CPU/frame, minflt %.0f/frame" % (p["ut"], p["st"], p["ut"] + p["st"], p["minf"]))
    print("%-34s %4s %7s %7s %7s %8s %7s %7s %8s" % ("category", "n", "user", "sys", "total", "minflt", "vol", "invol", "rq-wait"))
    for name, c in sorted(x["cats"].items(), key=lambda kv: -(kv[1]["ut"] + kv[1]["st"])):
        if c["ut"] + c["st"] < 0.05 and name == "other":
            continue
        print("%-34s %4d %7.2f %7.2f %7.2f %8.1f %7.1f %7.2f %8.2f" % (name[:34], c["n"], c["ut"], c["st"], c["ut"] + c["st"],
              c["minf"], c["vol"], c["inv"], c["wait"]))
    print("(ms per frame; faults, switches per frame; rq-wait = run-queue delay ms per frame, schedstat)")


def ab(a_dirs, b_dirs):
    A = [analyse(d) for d in a_dirs]
    B = [analyse(d) for d in b_dirs]
    keys = ["fps", "proc", "main", "pool", "tpf"]

    def val(x, key):
        if key == "fps":
            return x["fps"]
        if key == "tpf":
            return x["tpf"]
        if key == "proc":
            return x["proc"]["ut"] + x["proc"]["st"]
        c = x["cats"].get(key)
        return (c["ut"] + c["st"]) if c else 0.0

    for key in keys:
        va, vb = [val(x, key) for x in A], [val(x, key) for x in B]
        ma, mb = statistics.median(va), statistics.median(vb)
        print("%-6s A med %8.2f [%s]  B med %8.2f [%s]  B/A %.3f" % (key, ma, " ".join("%.2f" % v for v in va), mb,
              " ".join("%.2f" % v for v in vb), mb / ma if ma else 0))


def kv(line):
    return dict(p.split("=", 1) for p in line.split() if "=" in p)


def extras(d, flips):
    """Per-segment invariants written by eng_abrun.sh: audio (PS3_AUDIO_STATS lines inside the window),
    slot scheduler counter deltas per frame, shadow xfloat counter deltas."""
    out = {}
    wp = os.path.join(d, "window.txt")
    ap = os.path.join(d, "..", "audio_stats.txt")
    if os.path.exists(wp) and os.path.exists(ap):
        u0, u1 = (float(x) for x in open(wp).read().split())
        rows = [kv(l) for l in open(ap) if l.startswith("t=")]
        rows = [r for r in rows if u0 + 1.0 <= float(r["t"]) <= u1]   # whole seconds inside the window
        if rows:
            n = len(rows)
            out["audio_blocks_s"] = sum(int(r["blocks"]) for r in rows) / n
            out["audio_nz_s"] = sum(int(r["nz_blocks"]) for r in rows) / n
            out["audio_nonfinite"] = sum(int(r["nonfinite"]) for r in rows)
            out["audio_clipped"] = sum(int(r["clipped"]) for r in rows)
            out["audio_rms"] = (sum(float(r["rms"]) ** 2 for r in rows) / n) ** 0.5
            out["audio_peak"] = max(float(r["peak"]) for r in rows)
            out["audio_zero_run"] = max(int(r["zero_run_max"]) for r in rows)
    s0, s1 = os.path.join(d, "slots0.txt"), os.path.join(d, "slots1.txt")
    if os.path.exists(s0) and os.path.exists(s1):
        a, b = kv(open(s0).read()), kv(open(s1).read())
        for k in ("overflow", "blocks", "queued", "direct"):
            if k in a and k in b:
                out["slots_%s_per_frame" % k] = (int(b[k]) - int(a[k])) / float(flips)
        if "qwait_us_total" in a and "queued" in a:
            dq = int(b["queued"]) - int(a["queued"])
            out["slots_qwait_us_mean"] = (int(b["qwait_us_total"]) - int(a["qwait_us_total"])) / dq if dq > 0 else 0.0
        for k in ("task_us_avg", "stall_us", "qwait_us_max"):   # qwait_us_max: the last 250-ms CTL window only
            if k in b:
                out["slots_" + k] = int(b[k])
        if "qwait_hist" in a and "qwait_hist" in b:
            # The cumulative histogram gives the segment's max queue wait to within 2x (its top non-empty bucket)
            # and the count of long waits (>= 16 ms, i.e. a frame or more) per frame (review R22).
            dh = [int(y) - int(x) for x, y in zip(a["qwait_hist"].split(","), b["qwait_hist"].split(","))]
            lims = ["<1", "<2", "<4", "<8", "<16", "<32", "<64", ">=64"]
            top = max((i for i, v in enumerate(dh) if v > 0), default=None)
            out["slots_qwait_top"] = lims[top] if top is not None else "-"
            out["slots_qwait_ge16_per_frame"] = sum(dh[5:]) / float(flips)
    x0, x1 = os.path.join(d, "xf0.txt"), os.path.join(d, "xf1.txt")
    if os.path.exists(x0) and os.path.exists(x1):
        A = {l.split()[0]: kv(l) for l in open(x0) if l.strip() and not l.startswith("site ")}
        B = {l.split()[0]: kv(l) for l in open(x1) if l.strip() and not l.startswith("site ")}
        for op in B:
            if op in A:
                for k in ("lanes", "differ", "exact_ext", "in_ext", "approx_nonfinite_raw", "inf_times_zero",
                          "signed_zero", "opposite_sign"):
                    if k in B[op] and k in A[op]:
                        out["shadow_%s_%s" % (op, k)] = int(B[op][k]) - int(A[op][k])
                out["shadow_%s_ulp_max" % op] = int(B[op]["ulp_max"])
    return out


def table(dirs):
    """One line per run/segment: fps, process CPU, and the main thread, the pool and the two busiest others."""
    print("%-24s %6s %6s %5s %6s %6s %6s %6s %6s %7s %6s %6s" % ("segment", "fps", "proc", "sys", "pool", "p.inv", "p.rqw",
          "main", "m.rqw", "2nd", "3rd", "t/f"))
    for d in dirs:
        x = analyse(d)
        cats = x["cats"]
        pool = cats.get("pool", dict(ut=0, st=0, inv=0, wait=0))
        main = cats.get("main", dict(ut=0, st=0, wait=0))
        others = sorted(((c["ut"] + c["st"], n) for n, c in cats.items() if n not in ("pool", "main", "other")), reverse=True)
        o = ["%.1f" % v for v, n in others[:2]] + ["-", "-"]
        inval = os.path.exists(os.path.join(d, "INVALID"))
        print("%-24s %6.2f %6.1f %5.1f %6.1f %6.0f %6.1f %6.2f %6.2f %7s %6s %6.1f%s" % (
            os.path.basename(d.rstrip("/"))[:24], x["fps"], x["proc"]["ut"] + x["proc"]["st"], x["proc"]["st"],
            pool["ut"] + pool["st"], pool["inv"], pool["wait"], main["ut"] + main["st"], main["wait"], o[0], o[1], x["tpf"],
            "  INVALID" if inval else ""))
    print("(ms CPU per frame; p.inv = pool involuntary switches/frame; rqw = run-queue wait ms/frame; t/f = SPU tasks/frame)")
    if any(analyse(d)["schedcpu"] for d in dirs):
        print("(CPU from schedstat run time: these snapshots split /proc/*/stat on blanks and the thread names have "
              "spaces, so utime/stime are unusable; sys shows 0; review R34)")
    ex = [(os.path.basename(d.rstrip("/"))[:24], extras(d, analyse(d)["flips"])) for d in dirs]
    if any(e for _, e in ex):
        print("%-24s %7s %7s %6s %6s %7s %6s %6s %7s %7s %7s %6s %7s" % ("segment", "aud.b/s", "aud.nz/s", "nonfin", "clip",
              "rms", "peak", "0run", "ovf/f", "blk/f", "qwait", "qw.max", "qw16/f"))
        for name, e in ex:
            g = lambda k, f="%.1f": (f % e[k]) if k in e else "-"
            print("%-24s %7s %7s %6s %6s %7s %6s %6s %7s %7s %7s %6s %7s" % (name, g("audio_blocks_s"), g("audio_nz_s"),
                  g("audio_nonfinite", "%d"), g("audio_clipped", "%d"), g("audio_rms", "%.4f"), g("audio_peak", "%.3f"),
                  g("audio_zero_run", "%d"), g("slots_overflow_per_frame", "%.3f"), g("slots_blocks_per_frame", "%.3f"),
                  g("slots_qwait_us_mean", "%.0f"), g("slots_qwait_top", "%s"), g("slots_qwait_ge16_per_frame", "%.4f")))
        print("(audio: port blocks/s consumed and with data, real time = 187.5 per port; ovf/f, blk/f = slot valve "
              "and blocking-wait releases per frame; qwait = mean queue wait in us; qw.max = the segment's longest "
              "queue wait as a histogram bucket in ms; qw16/f = queue waits >= 16 ms per frame)")
        sh = [(n, e) for n, e in ex if any(k.startswith("shadow_") and k.endswith("_lanes") and e[k] for k in e)]
        for name, e in sh:
            print("shadow %s: " % name + " ".join("%s=%s" % (k[7:], e[k]) for k in sorted(e) if k.startswith("shadow_")))


def ols_effect(rows):
    """rows: (segment index, factor 0/1, value). Fits value = a + b*segment + c*factor; returns (c, se, b, n)."""
    n = len(rows)
    if n < 4 or len(set(r[1] for r in rows)) < 2:
        return None
    X = [[1.0, float(r[0]), float(r[1])] for r in rows]
    y = [r[2] for r in rows]
    A = [[sum(X[k][i] * X[k][j] for k in range(n)) for j in range(3)] for i in range(3)]
    a, b, c = A[0]; d, e, f = A[1]; g, h, i = A[2]
    det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g)
    if abs(det) < 1e-12:
        return None
    inv = [[(e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det],
           [(f * g - d * i) / det, (a * i - c * g) / det, (c * d - a * f) / det],
           [(d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det]]
    rhs = [sum(X[k][q] * y[k] for k in range(n)) for q in range(3)]
    beta = [sum(inv[r][q] * rhs[q] for q in range(3)) for r in range(3)]
    res = [y[k] - sum(beta[q] * X[k][q] for q in range(3)) for k in range(n)]
    s2 = sum(v * v for v in res) / (n - 3) if n > 3 else float("nan")
    return beta[2], (s2 * inv[2][2]) ** 0.5, beta[1], n


def fits(run_dir):
    """Time-term fits over an eng_abrun.sh run: slots vs pool (exact floats) and approx vs exact (slots on),
    per CPU set, for fps and process CPU per frame; INVALID segments are left out."""
    segs = []
    for d in sorted(os.listdir(run_dir)):
        m = re.match(r"seg(\d+)_m(\d+)_c([^_]+)_x(\d)", d)
        if not m or not os.path.exists(os.path.join(run_dir, d, "cpu1.txt")):
            continue
        if os.path.exists(os.path.join(run_dir, d, "INVALID")):
            print("  %s: INVALID (%s)" % (d, open(os.path.join(run_dir, d, "INVALID")).read().strip()))
            continue
        fl = re.search(r"flips=(\d+)", open(os.path.join(run_dir, d, "result.txt")).read())
        if not fl or int(fl.group(1)) == 0:
            print("  %s: INVALID (0 flips)" % d)
            continue
        x = analyse(os.path.join(run_dir, d))
        segs.append((int(m.group(1)), int(m.group(2)), m.group(3), int(m.group(4)), x["fps"],
                     x["proc"]["ut"] + x["proc"]["st"]))
    for cpus in sorted(set(s[2] for s in segs)):
        for name, sel, fac in (("slots vs pool (exact)", lambda s: s[3] == 0, lambda s: 1 if s[1] > 0 else 0),
                               ("approx vs exact (slots on)", lambda s: s[1] > 0, lambda s: s[3])):
            rows = [s for s in segs if s[2] == cpus and sel(s)]
            for label, idx in (("fps", 4), ("proc ms/frame", 5)):
                r = ols_effect([(s[0], fac(s), s[idx]) for s in rows])
                if r:
                    print("cpus %-8s %-27s %-14s effect %+7.2f (se %.2f, t %+.1f), drift %+.2f/segment, n=%d"
                          % (cpus, name, label, r[0], r[1], r[0] / r[1] if r[1] else float("nan"), r[2], r[3]))


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] == "--fit":
        fits(sys.argv[2])
        sys.exit(0)
    if len(sys.argv) > 1 and sys.argv[1] == "--table":
        table(sys.argv[2:])
        sys.exit(0)
    if len(sys.argv) > 1 and sys.argv[1] == "--ab":
        i = sys.argv.index("--")
        ab(sys.argv[2:i], sys.argv[i + 1:])
    else:
        for d in sys.argv[1:]:
            show(analyse(d))
