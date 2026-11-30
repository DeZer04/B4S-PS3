#!/usr/bin/env python3
"""Apply an agent's `diff -ru[N] <base> <agent>` patch to the main tree, file by file.

Agents diffed their copy (ag/<name>/{ps3recomp,port}) against ag/base, so headers look like
`+++ arm/ps3recomp/libs/...` or `+++ ag/spu/port/main.cpp`. This maps each file to the main tree
(ps3recomp/... -> F:/basara_work/ps3/ps3recomp/..., port/... -> F:/basara_work/ps3/recomp/port/...),
creates new files outright, and applies the rest with GNU patch (--dry-run first when --check).

Usage: python apply_ag_patch.py PATCH [--check]
"""
import os, re, subprocess, sys, tempfile

ROOT = "F:/basara_work/ps3"


def target_of(path):
    path = path.split("\t")[0].strip()
    m = re.search(r"(?:^|/)(ps3recomp|port)/(.*)$", path)
    if not m:
        return None
    return os.path.join(ROOT, "ps3recomp" if m.group(1) == "ps3recomp" else "recomp/port", m.group(2))


def chunks(text):
    """Yield (old_path, new_path, lines) per file; lines include the ---/+++ header."""
    cur, old = None, None
    for line in text.splitlines(keepends=True):
        if line.startswith("diff ") or line.startswith("Only in "):
            if cur:
                yield cur
            cur, old = None, None
            continue
        if line.startswith("--- ") and (cur is None or cur[2] and not cur[2][-1].startswith(("@@", " ", "+", "-", "\\"))):
            if cur:
                yield cur
            old, cur = line[4:], None
            continue
        if line.startswith("+++ ") and old is not None and cur is None:
            cur = (old, line[4:], ["--- " + old, line])
            continue
        if cur:
            cur[2].append(line)
    if cur:
        yield cur


def main():
    patch_path, check = sys.argv[1], "--check" in sys.argv
    text = open(patch_path, encoding="utf-8", errors="surrogateescape").read()
    ok = True
    for old, new, lines in chunks(text):
        tgt = target_of(new)
        if not tgt:
            print("SKIP (unmapped):", new.strip()); continue
        body = "".join(lines)
        is_new = "/dev/null" in old or not os.path.exists(tgt) and all(
            l.startswith(("+", "@@", "--- ", "+++ ", "\\")) for l in lines)
        if is_new and not os.path.exists(tgt):
            print("NEW  ", os.path.relpath(tgt, ROOT))
            if not check:
                os.makedirs(os.path.dirname(tgt), exist_ok=True)
                content = "".join(l[1:] for l in lines[2:] if l.startswith("+"))
                open(tgt, "w", encoding="utf-8", errors="surrogateescape", newline="").write(content)
            continue
        with tempfile.NamedTemporaryFile("w", suffix=".diff", delete=False, encoding="utf-8",
                                         errors="surrogateescape", newline="") as t:
            t.write(body)
            tmp = t.name
        args = ["patch", "--forward", "--batch", "--no-backup-if-mismatch", tgt, "-i", tmp]
        r = subprocess.run(args[:1] + ["--dry-run"] + args[1:], capture_output=True, text=True)
        status = "OK   " if r.returncode == 0 else "FAIL "
        if r.returncode == 0 and not check:
            r2 = subprocess.run(args, capture_output=True, text=True)
            status = "DONE " if r2.returncode == 0 else "FAIL2"
        print(status, os.path.relpath(tgt, ROOT), "" if r.returncode == 0 else r.stdout.strip().replace("\n", " | ")[:300])
        ok = ok and r.returncode == 0
        os.unlink(tmp)
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
