"""Decodes forms, alerts, menus and bitmaps in a .prc, to check the layouts the emulator relies on."""
import struct, sys
d = open(sys.argv[1], 'rb').read()
n = struct.unpack('>H', d[76:78])[0]
ent = [struct.unpack('>4sHI', d[78+i*10:88+i*10]) for i in range(n)] + [(b'', 0, len(d))]
OBJ = 'field control list table bitmap line frame rect label title popup graffiti gadget scrollbar'.split()
STY = 'button push checkbox popup selector repeat slider fslider'.split()
def u(f, b, o): return struct.unpack_from('>' + f, b, o)
def s(b, o):
    e = b.find(b'\0', o); return b[o:e][:24].decode('latin1') if 0 < o < len(b) else f'<bad offset {o}>'
def form(b):
    w = u('HHIH4h4hIHII', b, 0)
    print('  window flags %04x bounds %s bitmap %x frame %04x' % (w[3], w[4:8], w[12], w[13]))
    fid, attr, _, _, focus, dflt, hlp, menu, cnt, objs = u('HIIIHHHHHI', b, 40)
    print('  id', fid, 'attr %08x' % attr, 'focus', focus, 'default', dflt, 'help', hlp, 'menu', menu, 'objects', cnt, 'at', objs)
    for i in range(cnt):
        t, r, p = u('BBI', b, (objs or 68) + i * 6); k = OBJ[t] if t < len(OBJ) else t
        if k == 'control':
            v = u('H4hIHBBBB', b, p); x = (v[0], v[1:5], s(b, v[5]), 'attr %04x' % v[6], STY[v[7]], 'font', v[8], 'group', v[9])
        elif k == 'field':
            v = u('H4hHIIIHHHHHHHBB', b, p); x = (v[0], v[1:5], 'attr %04x' % v[5], 'max', v[11], 'font', v[16])
        elif k == 'list':
            v = u('H4hHIHhhBBII', b, p); x = (v[0], v[1:5], 'attr %04x' % v[5], 'items', v[7], 'font', v[10])
        elif k == 'label': v = u('HhhHBBI', b, p); x = (v[0], v[1:3], 'attr %04x' % v[3], 'font', v[4], s(b, v[6]))
        elif k == 'title': v = u('4hI', b, p); x = (v[:4], s(b, v[4]))
        elif k == 'bitmap': x = ('attr %04x pos %d,%d id %d' % u('HhhH', b, p),)
        elif k == 'gadget': x = u('HH4h', b, p)
        elif k == 'table': v = u('H4hHhhhhhIII', b, p); x = (v[0], v[1:5], 'attr %04x' % v[5], 'cols', v[6], 'rows', v[7], 'ptrs', v[11:])
        else: x = (b[p:p+16].hex(),)
        print('   ', k, '@%d' % p, *x)
for i, (t, r, o) in enumerate(ent[:-1]):
    b = d[o:ent[i+1][2]]; t = t.decode('latin1')
    if t == 'tFRM': print(t, r, len(b)); form(b)
    elif t == 'Talt': print(t, r, 'type %d help %d buttons %d default %d' % u('4H', b, 0), 'strings', b[8:].count(0))
    elif t == 'MBAR': print(t, r, len(b), b[:72].hex(' ', 2))
    elif t == 'Tbmp': print(t, r, len(b), b[:32].hex(' ', 2))
