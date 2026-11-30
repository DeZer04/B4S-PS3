#!/usr/bin/env python3
"""Build chosen lifted PPU functions without optimisation, by wrapping them in `#pragma clang optimize off/on`.

NDK clang 19 (r28c) crashes compiling two of Sengoku Basara 4's lifted functions for AArch64 -- in the machine
scheduler, and with that disabled, in the greedy register allocator -- at any stack size: func_0003C7F0
(ppu_recomp_000.cpp) and func_0003C848 (ppu_recomp_010.cpp). optnone keeps the rest of the chunk at -O1. The x86
build needs none of this. The patch is idempotent and marks itself, so a re-run changes nothing.

Usage:
  python patch_lift_optnone.py --lift DIR func_0003C7F0 func_0003C848
"""
import argparse, glob, os, re, sys

MARK_OFF = "#pragma clang optimize off   /* patch_lift_optnone.py */\n"
MARK_ON = "#pragma clang optimize on    /* patch_lift_optnone.py */\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--lift", required=True)
    ap.add_argument("funcs", nargs="+")
    args = ap.parse_args()

    want = set(args.funcs)
    found = set()
    for path in sorted(glob.glob(os.path.join(args.lift, "ppu_recomp_*.cpp"))):
        lines = open(path, encoding="utf-8", errors="surrogateescape").readlines()
        out, changed, open_fn = [], False, None
        for i, line in enumerate(lines):
            m = re.match(r"void (func_[0-9A-F]+)\(ppu_context\* ctx\) \{", line)
            if m:
                if open_fn:                                  # the previous wrapped function ended here
                    out.append(MARK_ON)
                    open_fn = None
                if m.group(1) in want:
                    found.add(m.group(1))
                    if not (out and out[-1] == MARK_OFF):
                        out.append(MARK_OFF)
                        open_fn = m.group(1)
                        changed = True
            out.append(line)
        if open_fn:
            out.append(MARK_ON)
        if changed:
            open(path, "w", encoding="utf-8", errors="surrogateescape", newline="").writelines(out)
            print("patched %s" % os.path.basename(path))
    missing = want - found
    if missing:
        sys.exit("not found: %s" % " ".join(sorted(missing)))


if __name__ == "__main__":
    main()
