"""Check PS3 PKG files: header fields and the SHA-1 footer (last 0x20 bytes)."""
import hashlib
import struct
import sys

for path in sys.argv[1:]:
    with open(path, "rb") as f:
        hdr = f.read(0xC0)
        magic, rev, typ, meta_off, meta_cnt, hdr_size, item_cnt, total, data_off, data_size = \
            struct.unpack(">4sHHIIIIQQQ", hdr[:0x30])
        cid = hdr[0x30:0x60].split(b"\0")[0].decode()
        f.seek(0, 2)
        size = f.tell()
        f.seek(0)
        h = hashlib.sha1()
        left = size - 0x20
        while left:
            chunk = f.read(min(left, 16 << 20))
            h.update(chunk)
            left -= len(chunk)
        footer = f.read(0x20)
    ok = footer[:20] == h.digest()
    print(f"{path.rsplit('/', 1)[-1]}: rev={rev:#06x} type={typ} items={item_cnt} "
          f"size_ok={total == size} sha1_ok={ok} cid={cid}", flush=True)
