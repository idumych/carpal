"""Differential fuzz: our 68000 core against Unicorn (QEMU). Needs unicorn and capstone.
usage: cpu_fuzz.py OUT.so [cases] [seed]"""
import collections, ctypes, os, random, re, subprocess, sys
from multiprocessing import Pipe, Process
from capstone import CS_ARCH_M68K, CS_MODE_BIG_ENDIAN, CS_MODE_M68K_000, Cs
from unicorn import *
from unicorn.m68k_const import *

here = os.path.dirname(os.path.abspath(__file__))
so, N, seed = sys.argv[1], int((sys.argv + [0, 0])[2] or 40000), int((sys.argv + [0, 0, 0])[3] or 1)
CODE, SRSAVE = 0x8000, 0x7000
R = [UC_M68K_REG_D0 + i for i in range(8)] + [UC_M68K_REG_A0 + i for i in range(8)]
SKIP = {"trap", "trapv", "rte", "reset", "stop", "chk", "illegal", "movec", "moves", "bkpt", "rtd", "dc"}
FLOW = re.compile(r"^(b(ra|sr|hi|ls|cc|cs|ne|eq|vc|vs|pl|mi|ge|lt|gt|le)|db\w+|jmp|jsr|rts|rtr)$")
INDEXED = re.compile(r"[ad]\d\.[wl]\b.*\)")
FULL_EXT = re.compile(r"\([ad]\d\.[wl]")  # index with no base: 68020 only
# Checked in directed() instead, because the reference is wrong or the input is undefined there:
# BCD on non-decimal digits, byte -(A7) in ADDX/SUBX (must step by 2), shifts of memory words.
BCD = {"abcd", "sbcd", "nbcd"}
def directed_only(m, ops):
    return m in BCD or (m in ("addx", "subx", "cmpm") and "a7" in ops) or (m in ("asl", "asr", "lsl", "lsr", "rol", "ror", "roxl", "roxr") and "," not in ops)
# Jumps land in the random image and Unicorn crashes translating FPU opcodes: allow no F-line words.
NO_F = bytes(b & 0x7F if b >= 0xF0 else b for b in range(256))

def reference(conn):
    while True:
        img, regs, ccr, count = conn.recv()
        u = Uc(UC_ARCH_M68K, UC_MODE_BIG_ENDIAN); u.ctl_set_cpu_model(UC_CPU_M68K_M68000)
        u.mem_map(0, 0x20000); u.mem_write(0, img)
        u.reg_write(UC_M68K_REG_SR, 0x2000 | ccr)
        for r, v in zip(R, regs): u.reg_write(r, v)
        try: u.emu_start(CODE, 0xFFFFFFFE, count=count)
        except UcError: conn.send(None); continue
        conn.send(([u.reg_read(r) & 0xFFFFFFFF for r in R] + [u.reg_read(UC_M68K_REG_PC)], bytes(u.mem_read(0, 0x20000))))

def start():
    a, b = Pipe(); p = Process(target=reference, args=(b,), daemon=True); p.start(); b.close()
    return a, p

def directed(L, ram):
    """Cases with an answer that needs no reference emulator."""
    def one(op, d=(0,) * 8, a=(0,) * 8, ccr=0):
        ram[CODE], ram[CODE + 1] = op >> 8, op & 255
        r = (ctypes.c_uint32 * 17)(*d, *a, CODE); c = L.go(r, ccr); return list(r), c
    n = 0
    bcd = lambda v: v // 10 << 4 | v % 10
    for x in range(100):
        for y in range(100):
            for cx in (0, 1):
                for op, val, carry in ((0xC300, x + y + cx, x + y + cx > 99), (0x8300, y - x - cx, y - x - cx < 0)):
                    r, c = one(op, (bcd(x), bcd(y)) + (0,) * 6, ccr=cx << 4 | 4)
                    res = bcd(val % 100)
                    assert r[1] == res and (c >> 4, c & 1, c >> 2 & 1) == (carry, carry, res == 0), (hex(op), x, y, cx, r[1], c); n += 1
    for kind in range(4):  # shift memory word by 1 == shift register word by 1 (fuzzed above)
        for left in (0, 1):
            for v in range(0, 65536, 7):
                for ccr in (0, 31):
                    ram[0x9000], ram[0x9001] = v >> 8, v & 255
                    _, c1 = one(0xE0D0 | kind << 9 | left << 8, a=(0x9000,) + (0,) * 7, ccr=ccr)
                    r, c2 = one(0xE240 | kind << 3 | left << 8, (v,) + (0,) * 7, ccr=ccr)
                    assert (ram[0x9000] << 8 | ram[0x9001], c1) == (r[0], c2), (kind, left, v); n += 1
    for op in (0xD10F, 0x910F):  # ADDX/SUBX.B -(A7),-(A0)
        r, _ = one(op, a=(0x9100,) + (0,) * 6 + (0x9200,)); assert (r[8], r[15]) == (0x90FF, 0x91FE); n += 1
    print("directed", n, "ok")

def main():
    subprocess.check_call(["gcc", "-O2", "-shared", "-fPIC", "-o", so, here + "/cpu_shim.c", here + "/../src/c/m68k.c"])
    L = ctypes.CDLL(so); ram = (ctypes.c_uint8 * 0x20000).in_dll(L, "ram")
    cs = Cs(CS_ARCH_M68K, CS_MODE_M68K_000 | CS_MODE_BIG_ENDIAN); rnd = random.Random(seed)
    ran, bad, shown, lost = (collections.Counter() for _ in range(4))
    directed(L, ram); conn, proc = start()
    for _ in range(N):
        code = bytearray(rnd.randbytes(10))
        if code[0] >> 4 in (10, 15): continue
        ins = next(cs.disasm(bytes(code), CODE), None)
        if ins and INDEXED.search(ins.op_str):  # clear the 68020-only scale/format bits
            for i in range(2, 10, 2): code[i] &= 0xF8
            ins = next(cs.disasm(bytes(code), CODE), None)
        if not ins: continue
        m, ops = ins.mnemonic.split(".")[0], ins.op_str
        if m in SKIP or m.startswith("bf") or re.search(r"\bsr\b|usp|invalid|\[|\*", ops) or FULL_EXT.search(ops) or directed_only(m, ops): continue
        if m == "btst" and ", #" in ops: continue  # capstone gets its length wrong
        flow = bool(FLOW.match(m))
        # Unicorn's flags are lazy, so guest code saves them itself: MOVE SR,(SRSAVE).w
        tail = b"\x60\xfe" if flow else b"\x40\xf8" + SRSAVE.to_bytes(2, "big") + b"\x60\xfe"
        img = bytearray(rnd.randbytes(0x20000).translate(NO_F))
        img[CODE:CODE + ins.size + len(tail)] = bytes(code[:ins.size]) + tail
        regs = [rnd.choice((rnd.getrandbits(32), rnd.getrandbits(8), rnd.getrandbits(16), 0, 0xFFFFFFFF, 0x80000000)) for _ in range(8)]
        regs += [rnd.randrange(0x9000, 0x17000) & ~1 for _ in range(8)]
        ccr = rnd.getrandbits(5); img = bytes(img)
        try:
            conn.send((img, regs, ccr, 1 if flow else 2)); ref = conn.recv()
        except (EOFError, ConnectionError):
            lost[m] += 1; proc.join(); conn, proc = start(); continue
        if ref is None: lost[m] += 1; continue
        want, wmem = ref; wmem = bytearray(wmem)
        a = (ctypes.c_uint32 * 17)(*regs, CODE); ctypes.memmove(ram, img, 0x20000)
        c = L.go(a, ccr)
        if c == -1: continue
        got, gmem = list(a), bytearray(ram)
        if flow: wc = c
        else:
            wc = wmem[SRSAVE + 1] & 31; want[16] -= 4
            wmem[SRSAVE:SRSAVE + 2] = gmem[SRSAVE:SRSAVE + 2]
        # Officially undefined: N,V after BCD; N,Z after DIV overflow.
        mask = 0b10101 if m in ("abcd", "sbcd", "nbcd") else 0b10011 if m in ("divs", "divu") and wc & 2 else 31
        ran[m] += 1
        if got != want or c < 0 or (c ^ wc) & mask or gmem != wmem:
            bad[m] += 1
            if shown[m] < 3:
                shown[m] += 1
                print("BAD", ins.mnemonic, ops, bytes(code[:ins.size]).hex(), "ccr", ccr, "got", c, "want", wc, "mem", gmem == wmem,
                      [(i, hex(g), hex(w)) for i, (g, w) in enumerate(zip(got, want)) if g != w][:4])
    print("ran", sum(ran.values()), "over", len(ran), "mnemonics; mismatches", dict(bad), "; reference failed", dict(lost))
    return bool(bad)

if __name__ == "__main__": sys.exit(main())
