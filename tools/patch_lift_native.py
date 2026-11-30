#!/usr/bin/env python3
"""Give chosen lifted PPU functions a native fast path: insert `if (HOOK(ctx)) return;` as the first statement of
each, where HOOK is a runtime function that returns 1 when it did the whole job and 0 to fall through to the
lifted body.

The lift calls its functions directly, so replacing one in the indirect-call table (ppu_register_function) misses
most of its callers; editing the lifted function itself covers them all. Sengoku Basara 4's guest memmove,
func_00FBF4A8, goes to ppu_native_memmove (runtime/ppu/ppu_loader.cpp). Idempotent; marks each insertion.

Usage:
  python patch_lift_native.py --lift DIR func_00FBF4A8=ppu_native_memmove [...]
"""
import argparse, glob, os, re, sys

MARK = "/* patch_lift_native.py */"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--lift", required=True)
    ap.add_argument("hooks", nargs="+", metavar="FUNC=HOOK")
    args = ap.parse_args()
    want = dict(h.split("=", 1) for h in args.hooks)
    found = set()
    for path in sorted(glob.glob(os.path.join(args.lift, "ppu_recomp_*.cpp"))):
        lines = open(path, encoding="utf-8", errors="surrogateescape").readlines()
        out, changed, decls = [], False, set()
        for i, line in enumerate(lines):
            out.append(line)
            m = re.match(r"void (func_[0-9A-F]+)\(ppu_context\* ctx\) \{", line)
            if m and m.group(1) in want:
                found.add(m.group(1))
                nxt = lines[i + 1] if i + 1 < len(lines) else ""
                if MARK not in nxt:
                    out.append("    if (%s(ctx)) return;   %s\n" % (want[m.group(1)], MARK))
                    decls.add(want[m.group(1)])
                    changed = True
        if changed:
            # Declarations go after the first include (ppu_recomp.h), before any use.
            for j, line in enumerate(out):
                if line.startswith("#include"):
                    for d in sorted(decls):
                        out.insert(j + 1, 'extern "C" int %s(ppu_context* ctx);   %s\n' % (d, MARK))
                    break
            open(path, "w", encoding="utf-8", errors="surrogateescape", newline="").writelines(out)
            print("patched %s" % os.path.basename(path))
    missing = set(want) - found
    if missing:
        sys.exit("not found: %s" % " ".join(sorted(missing)))


if __name__ == "__main__":
    main()
