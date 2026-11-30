"""List (and optionally extract small files from) a PS3 debug PKG.

usage: pkg_list.py PKG [--extract NAME OUTDIR]...
Debug PKGs (revision 0x0000) use a SHA-1 keystream keyed by the header digest at 0x60.
"""
import hashlib
import os
import struct
import sys


class DebugCipher:
    def __init__(self, digest):
        self.base = digest[0:8] * 2 + digest[8:16] * 2 + b"\0" * 0x18

    def crypt(self, rel_off, data):
        out = bytearray(len(data))
        block = rel_off // 16
        skip = rel_off % 16
        pos = 0
        while pos < len(data):
            ks = hashlib.sha1(self.base + struct.pack(">Q", block)).digest()[:16]
            n = min(16 - skip, len(data) - pos)
            for i in range(n):
                out[pos + i] = data[pos + i] ^ ks[skip + i]
            pos += n
            skip = 0
            block += 1
        return bytes(out)


def main():
    path = sys.argv[1]
    extract = []
    args = sys.argv[2:]
    while args:
        if args[0] == "--extract":
            extract.append((args[1], args[2]))
            args = args[3:]
        else:
            sys.exit(f"unknown arg {args[0]}")
    with open(path, "rb") as f:
        hdr = f.read(0xC0)
        magic, rev, typ, _, _, _, item_cnt, total, data_off, data_size = \
            struct.unpack(">4sHHIIIIQQQ", hdr[:0x30])
        assert magic == b"\x7fPKG", magic
        if rev != 0:
            sys.exit(f"retail PKG (rev {rev:#x}): not handled")
        cid = hdr[0x30:0x60].split(b"\0")[0].decode()
        cipher = DebugCipher(hdr[0x60:0x70])
        f.seek(data_off)
        table = cipher.crypt(0, f.read(item_cnt * 0x20))
        items = []
        for i in range(item_cnt):
            name_off, name_size, off, size, flags, _ = struct.unpack(">IIQQII", table[i * 0x20:(i + 1) * 0x20])
            f.seek(data_off + name_off)
            name = cipher.crypt(name_off, f.read(name_size)).decode(errors="replace")
            items.append((name, off, size, flags))
        print(f"# {os.path.basename(path)} cid={cid} items={item_cnt}")
        total_files = 0
        for name, off, size, flags in items:
            kind = flags & 0xFF
            if kind == 4:
                continue  # directory
            total_files += size
            print(f"{size:>12} {flags:#010x} {name}")
        print(f"# file bytes {total_files}")
        for want, outdir in extract:
            for name, off, size, flags in items:
                if name == want:
                    f.seek(data_off + off)
                    data = cipher.crypt(off, f.read(size))
                    dst = os.path.join(outdir, name.replace("/", os.sep))
                    os.makedirs(os.path.dirname(dst), exist_ok=True)
                    with open(dst, "wb") as out:
                        out.write(data)
                    print(f"extracted {name} -> {dst}")


main()
