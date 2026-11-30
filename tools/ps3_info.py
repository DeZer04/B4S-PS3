"""Print PARAM.SFO entries, or a SELF/EDAT's header and NPD block."""
import struct
import sys

NPD_LICENSE = {1: "network", 2: "local (needs .rap/act.dat)", 3: "free (no .rap)"}


def sfo(data):
    magic, ver, key_off, data_off, n = struct.unpack("<4sIIII", data[:20])
    for i in range(n):
        k_off, fmt, length, maxlen, d_off = struct.unpack("<HHIII", data[20 + i * 16:36 + i * 16])
        key = data[key_off + k_off:].split(b"\0")[0].decode()
        raw = data[data_off + d_off:data_off + d_off + length]
        val = struct.unpack("<I", raw)[0] if fmt == 0x0404 else raw.rstrip(b"\0").decode(errors="replace")
        print(f"  {key} = {val!r}")


def npd(data, at):
    magic, ver, lic, app_type = struct.unpack(">4sIII", data[at:at + 16])
    cid = data[at + 16:at + 0x40].split(b"\0")[0].decode()
    print(f"  NPD v{ver} license={lic} ({NPD_LICENSE.get(lic, '?')}) app_type={app_type:#x} cid={cid}")


def self_info(data):
    magic, ver, key_rev, hdr_type, meta_off, hdr_len, data_len = struct.unpack(">4sIHHIQQ", data[:32])
    print(f"  SCE v{ver} key_rev={key_rev:#x} header_type={hdr_type} header_len={hdr_len:#x} data_len={data_len:#x}")
    if hdr_type != 1:
        return
    # Extended SELF header.
    (self_type, appinfo_off, elf_off, phdr_off, shdr_off, sinfo_off, ver_off, ctrl_off,
     ctrl_size) = struct.unpack(">9Q", data[32:32 + 72])
    auth_id, vendor_id, app_type, app_ver = struct.unpack(">QIIQ", data[appinfo_off:appinfo_off + 24])
    print(f"  auth_id={auth_id:#x} vendor={vendor_id:#x} self_type={app_type} (4=APP? 8=NPDRM) app_ver={app_ver:#x}")
    pos, end = ctrl_off, ctrl_off + ctrl_size
    while pos < end:
        ctype, csize, _ = struct.unpack(">IIQ", data[pos:pos + 16])
        if ctype == 3:
            npd(data, pos + 16)
        if csize == 0:
            break
        pos += csize
    # The ELF header (unencrypted copy).
    e = data[elf_off:elf_off + 64]
    print(f"  ELF class={e[4]} machine={struct.unpack('>H', e[18:20])[0]:#x} "
          f"entry={struct.unpack('>Q', e[24:32])[0]:#x} phnum={struct.unpack('>H', e[56:58])[0]}")


for path in sys.argv[1:]:
    data = open(path, "rb").read()
    print(path)
    if data[:4] == b"\0PSF":
        sfo(data)
    elif data[:4] == b"SCE\0":
        self_info(data)
    elif data[:4] == b"NPD\0":
        npd(data, 0)
        flags, = struct.unpack(">I", data[0x80:0x84])
        print(f"  EDAT flags={flags:#x}")
    else:
        print("  magic", data[:4])
