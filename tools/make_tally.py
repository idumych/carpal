"""Builds apps/tally.prc, the bundled original sample app: 68k code and resources written from scratch."""
import struct, sys
W, L = lambda v: struct.pack('>H', v & 0xFFFF), lambda v: struct.pack('>I', v & 0xFFFFFFFF)
z = lambda s: s.encode() + b'\0'
even = lambda b: b + b'\0' * (len(b) & 1)

class Asm:
    def __init__(s): s.b = bytearray(); s.labels = {}; s.fix = []
    def w(s, *v): [s.b.extend(W(x)) for x in v]
    def label(s, n): s.labels[n] = len(s.b)
    def br(s, op, n): s.w(op); s.fix.append((len(s.b), n)); s.w(0)          # 16-bit pc-relative
    def pushw(s, v): s.w(0x3F3C, v)                                           # move.w #v,-(sp)
    def pushl(s, v): s.w(0x2F3C, v >> 16, v)                                  # move.l #v,-(sp)
    def pea(s, d): s.w(0x486E, d)                                             # pea d(a6)
    def trap(s, t, pop): s.w(0x4E4F, t); pop and s.w(0x4FEF, pop)             # trap #15; lea pop(sp),sp
    def done(s):
        for at, n in s.fix: s.b[at:at + 2] = W(s.labels[n] - at)
        return bytes(s.b)
BRA, BEQ, BNE, BSR = 0x6000, 0x6700, 0x6600, 0x6100
EV, ERR, COUNT, BUF = -24, -26, -28, -48          # locals off A6
CREATOR = 0x54414C59  # 'TALY'

a = Asm()
a.w(0x4E56, -64)                                                              # link a6,#-64
a.pea(-52); a.pea(-56); a.pea(-60); a.trap(0xA08F, 12)                        # SysAppStartup
a.w(0x426E, COUNT)                                                            # clr.w COUNT(a6)
a.pushw(2); a.pea(COUNT); a.pushw(1); a.pushl(CREATOR); a.trap(0xA22E, 12)    # PrefGetAppPreferencesV10
a.pushw(1000); a.trap(0xA19B, 2)                                              # FrmGotoForm
a.label('loop')
a.pushl(0xFFFFFFFF); a.pea(EV); a.trap(0xA11D, 8)                             # EvtGetEvent
a.pea(EV); a.trap(0xA0A9, 4); a.w(0x4A00); a.br(BNE, 'loop')                  # SysHandleEvent
a.pea(ERR); a.pea(EV); a.pushl(0); a.trap(0xA1BF, 12); a.w(0x4A00); a.br(BNE, 'loop')  # MenuHandleEvent
def on(ev, label): a.w(0x0C6E, ev, EV); a.br(BEQ, label)                      # cmpi.w #ev,EV(a6)
on(22, 'quit'); on(23, 'load'); on(24, 'open'); on(9, 'button'); on(21, 'menu'); on(4, 'key')
a.label('pass'); a.pea(EV); a.trap(0xA1A0, 4); a.br(BRA, 'loop')              # FrmDispatchEvent
a.label('load'); a.pushw(1000); a.trap(0xA16F, 2); a.w(0x2F08); a.trap(0xA174, 4); a.br(BRA, 'loop')
a.label('open'); a.trap(0xA173, 0); a.w(0x2F08); a.trap(0xA171, 4); a.br(BSR, 'show'); a.br(BRA, 'loop')
a.label('button')
for i, l in ((1001, 'up'), (1002, 'down'), (1003, 'reset')): a.w(0x0C6E, i, EV + 8); a.br(BEQ, l)
a.br(BRA, 'pass')
a.label('key'); a.w(0x0C6E, 0x0B, EV + 8); a.br(BEQ, 'up'); a.w(0x0C6E, 0x0C, EV + 8); a.br(BEQ, 'down'); a.br(BRA, 'pass')
a.label('up'); a.w(0x526E, COUNT); a.br(BRA, 'redraw')                        # addq.w #1
a.label('down'); a.w(0x536E, COUNT); a.br(BRA, 'redraw')                      # subq.w #1
a.label('reset'); a.pushw(1100); a.trap(0xA192, 2); a.w(0x4A40); a.br(BNE, 'loop'); a.w(0x426E, COUNT)
a.label('redraw'); a.br(BSR, 'show'); a.br(BRA, 'loop')
a.label('menu'); a.pushw(1101); a.trap(0xA192, 2); a.br(BRA, 'loop')          # About
a.label('quit')
a.pushw(2); a.pea(COUNT); a.pushw(1); a.pushl(CREATOR); a.trap(0xA22F, 12)    # PrefSetAppPreferencesV10
a.trap(0xA1A1, 0); a.w(0x7000, 0x4E5E, 0x4E75)                                # close forms; moveq #0; unlk; rts
a.label('show')                                                               # number in LED type, centred
a.pushl(0); a.pushw(0); a.pushw(0)                                            # RectangleType on the stack
a.w(0x2EBC, 20, 40); a.w(0x2F7C, 120, 24, 4)                                  # {20,40,120,24}
a.w(0x204F); a.pushw(0); a.w(0x2F08); a.trap(0xA219, 6); a.w(0x504F)          # WinEraseRectangle
a.w(0x302E, COUNT, 0x48C0, 0x2F00); a.pea(BUF); a.trap(0xA0C9, 8)             # StrIToA
a.w(0x1F3C, 6 << 8 >> 8); a.trap(0xA164, 2)                                   # FntSetFont(ledFont)
a.pea(BUF); a.trap(0xA0C7, 4); a.w(0x3600)                                    # StrLen -> d3
a.w(0x3F03); a.pea(BUF); a.trap(0xA16B, 6)                                    # FntCharsWidth
a.w(0x323C, 160, 0x9240, 0xE241)                                              # d1 = (160 - width) / 2
a.pushw(42); a.w(0x3F01, 0x3F03); a.pea(BUF); a.trap(0xA220, 10)              # WinDrawChars
a.w(0x1F3C, 0); a.trap(0xA164, 2); a.w(0x4E75)
code = a.done()

def form(fid, menu, objs):
    head = W(160) + W(160) + L(0) + W(0x1200) + struct.pack('>4h', 0, 0, 160, 160) + bytes(8) + L(0) + W(0) + L(0) + L(0)
    head += W(fid) + L(0x80000000) + L(0) + L(0) + W(0xFFFF) + W(0) + W(0) + W(menu) + W(len(objs)) + L(0)
    assert len(head) == 68
    table, body, at = b'', b'', 68 + 6 * len(objs)
    for t, o in objs: table += bytes([t, 0]) + L(at + len(body)); body += even(o)
    return head + table + body
title = lambda s: (9, bytes(12) + z(s))
label = lambda i, x, y, s, f=0: (8, W(i) + W(x) + W(y) + W(0x8000) + bytes([f, 0]) + L(0) + z(s))
button = lambda i, x, y, w, h, s, f=0: (1, W(i) + struct.pack('>4h', x, y, w, h) + L(0) + W(0xC900) + bytes([0, f, 0, 0]) + z(s))
alert = lambda kind, t, m, *b: W(kind) + W(0) + W(len(b)) + W(0) + z(t) + z(m) + b''.join(map(z, b))
def menubar(mid, name, items):
    n = len(items); off = 32 + 34; strs = off + 8 * n; blob = z(name); recs = b''
    for i, s in items: recs += W(i) + b'\0\0' + L(strs + len(blob)); blob += z(s)
    m = L(0) + bytes(8) + L(0) + bytes(8) + L(strs) + W(n) + L(off)
    return bytes(20) + W(0xFFFF) + L(0) + W(1) + L(0) + m + recs + blob

res = [(b'code', 1, code),
  (b'tFRM', 1000, form(1000, 1000, [title('Tally'), label(1010, 48, 22, 'Count so far'),
     button(1001, 20, 78, 54, 26, '+ 1', 1), button(1002, 86, 78, 54, 26, '- 1', 1), button(1003, 55, 122, 50, 14, 'Reset')])),
  (b'Talt', 1100, alert(1, 'Reset', 'Set the count back to zero?', 'Reset', 'Keep')),
  (b'Talt', 1101, alert(0, 'About Tally', 'A small counter made for this emulator. The Up and Down buttons work too.', 'OK')),
  (b'MBAR', 1000, menubar(1000, 'Tally', [(2000, 'About Tally')]))]
head = z('Tally').ljust(32, b'\0') + W(1) + W(1) + bytes(24) + b'appl' + L(CREATOR) + L(0) + L(0) + W(len(res))
at, table, body = 78 + 10 * len(res) + 2, b'', b''
for t, i, d in res: table += t + W(i) + L(at + len(body)); body += even(d)
open(sys.argv[1], 'wb').write(head + table + b'\0\0' + body)
print('tally', len(code), 'bytes of code,', at + len(body), 'total')
