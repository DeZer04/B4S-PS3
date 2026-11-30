"""Minimal GDB remote-protocol client for RPCS3's GDB server: list threads, print each one's
PC/LR (and disassemble around the PC with capstone), then let the emulator continue.

usage: gdb_peek.py [host:port] [--mem ADDR LEN]...
"""
import socket
import struct
import sys

import capstone

addr = "127.0.0.1:2345"
want_suffix = "1000000"
mem_reads = []
args = sys.argv[1:]
while args:
    if args[0] == "--mem":
        mem_reads.append((int(args[1], 16), int(args[2], 0)))
        args = args[3:]
    else:
        addr = args[0]
        args = args[1:]
host, port = addr.split(":")
s = socket.create_connection((host, int(port)), timeout=10)


def send(cmd):
    pkt = f"${cmd}#{sum(cmd.encode()) & 0xFF:02x}".encode()
    s.sendall(pkt)
    return recv()


def recv():
    buf = b""
    while True:
        c = s.recv(1)
        if not c:
            raise EOFError
        if c == b"+":
            continue
        if c == b"$":
            break
    while not buf.endswith(b"#"):
        buf += s.recv(1)
    s.recv(2)
    s.sendall(b"+")
    return buf[:-1].decode(errors="replace")


print("stop:", send("?"))
threads = []
reply = send("qfThreadInfo")
while reply.startswith("m"):
    threads += reply[1:].split(",")
    reply = send("qsThreadInfo")
print("threads:", len(threads))
md = capstone.Cs(capstone.CS_ARCH_PPC, capstone.CS_MODE_64 | capstone.CS_MODE_BIG_ENDIAN)


def read_mem(a, n):
    r = send(f"m{a:x},{n:x}")
    return bytes.fromhex(r) if r and not r.startswith("E") else b""


for t in threads:
    send(f"Hg{t}")
    name = send(f"qThreadExtraInfo,{t}")
    try:
        name = bytes.fromhex(name).decode(errors="replace")
    except ValueError:
        pass
    pc = send("p40")  # PC (regnum 64)
    lr = send("p43")  # LR (regnum 67)
    print(f"thread {t} {name!r} pc={pc} lr={lr}")
    if t.endswith(want_suffix) and pc and not pc.startswith("E"):
        pcv = int(pc, 16)
        code = read_mem(pcv - 32, 64)
        for ins in md.disasm(code, pcv - 32):
            print(f"    {ins.address:#010x}{' <' if ins.address == pcv else '  '} {ins.mnemonic} {ins.op_str}")
        # Back chain: 64-bit frames, saved LR at 16(r1).
        sp = int(send("p1"), 16)
        frames = []
        for _ in range(14):
            fr = read_mem(sp, 24)
            if len(fr) < 24:
                break
            sp = struct.unpack(">Q", fr[0:8])[0]
            saved = read_mem(sp + 16, 8) if sp else b""
            if not sp or len(saved) < 8:
                break
            frames.append(struct.unpack(">Q", saved)[0])
        print("    callers:", " ".join(f"{x:#x}" for x in frames))
for a, n in mem_reads:
    print(f"mem {a:#x}: {read_mem(a, n).hex()}")
s.sendall(b"$c#63")
print("continued")
