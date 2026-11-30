# gdb helper: read big-endian guest memory of a ps3recomp port. Loaded with: gdb -x gdb_guest.py
import gdb, struct
def vmb():
    return int(gdb.parse_and_eval("(unsigned long)*(unsigned char**)&vm_base"))
def r32(ea):
    m = gdb.selected_inferior().read_memory(vmb() + ea, 4)
    return struct.unpack(">I", bytes(m))[0]
def ctx_of_thread(num):
    gdb.execute("thread %d" % num, to_string=True)
    return int(gdb.parse_and_eval("(unsigned long)*(void**)&g_active_ctx"))
def gpr(ctx, n):
    m = gdb.selected_inferior().read_memory(ctx + n * 8, 8)
    return struct.unpack("<Q", bytes(m))[0]
class GuestDump(gdb.Command):
    """gdump EA N: print N big-endian words at guest EA"""
    def __init__(self): super().__init__("gdump", gdb.COMMAND_DATA)
    def invoke(self, arg, tty):
        a = [int(x, 0) for x in arg.split()]
        ea, n = a[0], (a[1] if len(a) > 1 else 16)
        for i in range(0, n, 8):
            print("%08X: %s" % (ea + i * 4, " ".join("%08X" % r32(ea + (i + j) * 4) for j in range(min(8, n - i)))))
GuestDump()
class MainWait(gdb.Command):
    """mainwait: label the main thread's func_00E3A830 loop compares"""
    def __init__(self): super().__init__("mainwait", gdb.COMMAND_DATA)
    def invoke(self, arg, tty):
        ctx = ctx_of_thread(1)
        r31 = gpr(ctx, 31) & 0xFFFFFFFF
        p = r32(r31 + 0x46110); want = r32(r31 + 0x4610C)
        print("main ctx=%#x r31=%#010x labelptr=%#010x label=%#010x want=%#010x" % (ctx, r31, p, r32(p), want))
MainWait()

class GuestSave(gdb.Command):
    """gsave EA N PATH: write N bytes of guest memory at EA to a host file"""
    def __init__(self): super().__init__("gsave", gdb.COMMAND_DATA)
    def invoke(self, arg, tty):
        a = arg.split()
        ea, n, path = int(a[0], 0), int(a[1], 0), a[2]
        data = gdb.selected_inferior().read_memory(vmb() + ea, n)
        open(path, "wb").write(bytes(data))
        print("saved 0x%X bytes from 0x%08X to %s" % (n, ea, path))
GuestSave()
