"""Decrypt every NPD (SDAT/EDAT) file under a directory in place, through `rpcs3 --decrypt`.

usage: decrypt_sdat_tree.py RPCS3_EXE ROOT
Each file is replaced by its decrypted copy only when RPCS3 wrote a non-empty .unedat that is
smaller than the encrypted file. Failures are listed at the end and left untouched.
"""
import os
import subprocess
import sys
import time

rpcs3, root = sys.argv[1], sys.argv[2]
files = []
for dirpath, _, names in os.walk(root):
    for n in names:
        p = os.path.join(dirpath, n)
        if n.endswith(".unedat"):
            continue
        with open(p, "rb") as f:
            if f.read(4) == b"NPD\0":
                files.append(os.path.normpath(p))
total_bytes = sum(os.path.getsize(p) for p in files)
print(f"{len(files)} NPD files, {total_bytes / 2**30:.2f} GiB", flush=True)

batches, cur, length = [], [], 0
for p in files:
    if cur and (length + len(p) + 13 > 24000 or len(cur) >= 300):
        batches.append(cur)
        cur, length = [], 0
    cur.append(p)
    length += len(p) + 13
if cur:
    batches.append(cur)

failed = []
done = 0
t0 = time.time()
for i, batch in enumerate(batches):
    # One --decrypt per path: the option takes a single value per occurrence.
    args = [a for p in batch for a in ("--decrypt", p)]
    subprocess.run([rpcs3, *args], cwd=os.path.dirname(rpcs3),
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=3600)
    for p in batch:
        out = p + ".unedat"
        if os.path.isfile(out) and 0 < os.path.getsize(out) < os.path.getsize(p):
            os.replace(out, p)
            done += 1
        else:
            failed.append(p)
    print(f"batch {i + 1}/{len(batches)}: {done} decrypted, {len(failed)} failed, "
          f"{time.time() - t0:.0f} s", flush=True)
print("failed:", *failed[:20], sep="\n  ")
