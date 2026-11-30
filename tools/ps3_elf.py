"""Survey a decrypted PS3 EBOOT.elf: segments, imported libraries, embedded SPU ELFs."""
import collections
import struct
import sys

data = open(sys.argv[1], "rb").read()
assert data[:4] == b"\x7fELF" and data[4] == 2 and data[5] == 2
e_entry, e_phoff, e_shoff = struct.unpack(">QQQ", data[24:48])
e_phentsize, e_phnum, e_shentsize, e_shnum = struct.unpack(">HHHH", data[54:62])

PT = {1: "LOAD", 7: "TLS", 0x60000001: "PROC_PARAM", 0x60000002: "PROC_PRX",
      0x700000A4: "SCE_PPURELA"}
segs = []
print("program headers:")
for i in range(e_phnum):
    p_type, p_flags, p_off, p_vaddr, _, p_filesz, p_memsz, p_align = struct.unpack(
        ">IIQQQQQQ", data[e_phoff + i * e_phentsize:e_phoff + (i + 1) * e_phentsize])
    segs.append((p_type, p_flags, p_off, p_vaddr, p_filesz, p_memsz))
    perm = "".join(c if p_flags & b else "-" for c, b in (("r", 4), ("w", 2), ("x", 1)))
    print(f"  {PT.get(p_type, hex(p_type)):12} {perm} off={p_off:#010x} vaddr={p_vaddr:#010x} "
          f"filesz={p_filesz / 1048576:7.2f} MiB memsz={p_memsz / 1048576:7.2f} MiB")


def v2o(addr):
    for p_type, _, off, vaddr, filesz, _ in segs:
        if p_type == 1 and vaddr <= addr < vaddr + filesz:
            return off + addr - vaddr
    return None


def u32(addr):
    return struct.unpack(">I", data[v2o(addr):v2o(addr) + 4])[0]


def cstr(addr):
    o = v2o(addr)
    return data[o:data.index(b"\0", o)].decode()


# sys_process_prx_info: libent/libstub ranges.
for p_type, _, off, vaddr, filesz, _ in segs:
    if p_type == 0x60000002:
        size, magic, ver, sdk, libent_s, libent_e, libstub_s, libstub_e = struct.unpack(
            ">IIIIIIII", data[off:off + 32])
        print(f"\nimports (libstub {libstub_s:#x}-{libstub_e:#x}):")
        addr = libstub_s
        total_funcs = 0
        mods = []
        while addr < libstub_e:
            s_size = data[v2o(addr)]
            num_func, num_var = struct.unpack(">HH", data[v2o(addr) + 6:v2o(addr) + 10])
            name = cstr(u32(addr + 0x10))
            mods.append((name, num_func, num_var))
            total_funcs += num_func
            addr += s_size
        for name, nf, nv in sorted(mods):
            print(f"  {name:28} funcs={nf:4} vars={nv}")
        print(f"  {len(mods)} modules, {total_funcs} functions")

# Embedded SPU ELFs (32-bit, big-endian, machine 0x17).
spu = []
pos = 0
while True:
    pos = data.find(b"\x7fELF\x01\x02\x01", pos)
    if pos < 0:
        break
    machine = struct.unpack(">H", data[pos + 18:pos + 20])[0]
    if machine == 0x17:
        phoff, shoff = struct.unpack(">II", data[pos + 28:pos + 36])
        phentsize, phnum, shentsize, shnum = struct.unpack(">HHHH", data[pos + 42:pos + 50])
        code = 0
        for i in range(phnum):
            p = pos + phoff + i * phentsize
            p_type, p_off, p_vaddr, _, p_filesz, p_memsz, p_flags = struct.unpack(">IIIIIII", data[p:p + 28])
            if p_type == 1 and p_flags & 1:
                code += p_filesz
        end = max(pos + shoff + shnum * shentsize, pos + phoff + phnum * phentsize)
        spu.append((pos, code, end - pos))
    pos += 4
print(f"\nembedded SPU ELFs: {len(spu)}, executable bytes {sum(c for _, c, _ in spu) / 1024:.0f} KiB")
sizes = collections.Counter()
for off, code, span in spu:
    sizes[(code // 4096) * 4] += 1
print("  by code size (KiB bucket: count):", dict(sorted(sizes.items())))

# Recognisable strings: SPURS/job/task names, engine identification.
for needle in (b"MT Framework", b"MTFramework", b"cellSpursJob", b"SPURS", b"spurs", b".spu.elf", b"_spu", b"job_"):
    n = data.count(needle)
    if n:
        print(f"  {needle.decode():14} x{n}")
