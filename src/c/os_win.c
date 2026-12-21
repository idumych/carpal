// Window, font and drawing calls. A window handle is a guest WindowType (40 bytes).
#include "os.h"
#include <string.h>

Gfx win;
Canvas screen;
static uint8_t s_bits[80 * SCR_H];
static uint32_t s_draw, s_display;
#define NOWIN 0
// WindowType offsets
enum { W_W = 0, W_H = 2, W_FLAGS = 8, W_BOUNDS = 10, W_CLIP = 18, W_BITS = 26, W_FRAME = 30 };

uint32_t win_display(void) { return s_display; }
uint32_t win_current(void) { return s_draw; }
void win_set(uint32_t w) {  // draw into guest window w (forms, off-screen) or the display
  s_draw = w ? w : s_display;
  static Canvas off;
  uint32_t bits = mem_r32(s_draw + W_BITS);
  Rect b = rect_get(s_draw + W_BOUNDS);
  if (bits) { canvas_init(&off, guest_ram + (bits - RAM_BASE), mem_r16(s_draw + W_W), mem_r16(s_draw + W_H)); win.dst = &off; win.ox = win.oy = 0; }
  else { screen.clip = (Rect){0, 0, SCR_W, SCR_H}; win.dst = &screen; win.ox = b.x; win.oy = b.y; }
  int l = (int16_t)mem_r16(s_draw + W_CLIP), t = (int16_t)mem_r16(s_draw + W_CLIP + 2);
  int r = (int16_t)mem_r16(s_draw + W_CLIP + 4), m = (int16_t)mem_r16(s_draw + W_CLIP + 6);
  Rect full = win.dst->clip;
  if (!bits) full = rect_and(full, b);
  if (r || m) full = rect_and(full, (Rect){l + win.ox, t + win.oy, r - l + 1, m - t + 1});
  win.dst->clip = full;
}
void win_reset(void) {
  canvas_init(&screen, s_bits, SCR_W, SCR_H);
  memset(s_bits, 0, sizeof s_bits); gfx_dirty = true;
  memset(&win, 0, sizeof win); win.fore = 15;
  s_display = ptr_new(40); mem_fill(s_display, 0, 40);
  mem_w16(s_display, SCR_W); mem_w16(s_display + 2, SCR_H);
  rect_put(s_display + W_BOUNDS, (Rect){0, 0, SCR_W, SCR_H});
  win_set(s_display);
}

// FrameType: bits 0-1 width, 2 shadow (width in 2-3), corner radius in bits 8-15.
void win_frame(Rect r, uint16_t f, GfxOp op, uint8_t color) {
  int w = f & 3, corner = f >> 8, shadow = f >> 2 & 3;
  gfx_frame(&win, r, w, corner, op, color);
  for (int i = 0; i < shadow; i++) {
    gfx_line(&win, r.x + r.w + w + i, r.y + corner / 2 + 1, r.x + r.w + w + i, r.y + r.h + w + i, op, color);
    gfx_line(&win, r.x + corner / 2 + 1, r.y + r.h + w + i, r.x + r.w + w + i, r.y + r.h + w + i, op, color);
  }
}

static uint8_t bmp_shade(uint32_t bits, int row, int x, int depth) {
  uint8_t b = mem_r8(bits + row + x * depth / 8);
  int v = b >> (8 - depth - x * depth % 8) & ((1 << depth) - 1);
  return depth == 1 ? v * 15 : depth == 2 ? v * 5 : v;
}
// BitmapType: w, h, rowBytes, flags, pixelSize, version, nextDepthOffset (longs), transparentIndex, compression.
void win_bitmap(uint32_t p, int x, int y) {
  uint32_t best = 0;
  for (uint32_t q = p; q;) {  // pick the deepest version up to 4 bits
    int d = mem_r8(q + 9) ? mem_r8(q + 8) : 1, next = mem_r8(q + 9) ? mem_r16(q + 10) : 0;
    if (d <= 4) best = q;
    q = next ? q + next * 4 : 0;
    if (cpu.stop) return;
  }
  if (!best) { p = 0; return; }
  int w = mem_r16(best), h = mem_r16(best + 2), rb = mem_r16(best + 4), fl = mem_r16(best + 6);
  int ver = mem_r8(best + 9), depth = ver ? mem_r8(best + 8) : 1, comp = ver >= 2 ? mem_r8(best + 13) : 0;
  uint32_t bits = best + 16 + (fl & 0x4000 ? 2 + mem_r16(best + 16) * 4 : 0);
  int clear = ver >= 2 && (fl & 0x2000) ? mem_r8(best + 12) : -1;
  if (!depth) depth = 1;
  if (!(fl & 0x8000)) {
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) {
      uint8_t v = bmp_shade(bits, j * rb, i, depth);
      if (clear < 0 || v != clear * (15 / ((1 << depth) - 1))) gfx_pixel(&win, x + i, y + j, OP_SET, v);
    }
    return;
  }
  if (rb > 80 || comp == 2) return;  // PackBits images are not supported
  uint8_t row[80] = {0};
  uint32_t s = bits + 2;  // skip the compressed size
  for (int j = 0; j < h && !cpu.stop; j++) {
    if (comp == 1) for (int i = 0; i < rb;) { int n = mem_r8(s++); uint8_t v = mem_r8(s++); while (n-- && i < rb) row[i++] = v; if (cpu.stop) return; }
    else for (int i = 0; i < rb; i += 8) {  // scan line: a mask of bytes that differ from the row above
      uint8_t m = mem_r8(s++);
      for (int k = 0; k < 8 && i + k < rb; k++) if (m & 0x80 >> k) row[i + k] = mem_r8(s++);
    }
    for (int i = 0; i < w; i++) {
      int v = row[i * depth / 8] >> (8 - depth - i * depth % 8) & ((1 << depth) - 1);
      if (v != clear) gfx_pixel(&win, x + i, y + j, OP_SET, v * (15 / ((1 << depth) - 1)));
    }
  }
}

static int text_arg(char *b, int cap, uint32_t p, int n) { if (n > cap) n = cap; if (n < 0) n = 0; mem_read(p, b, n); return n; }

bool win_trap(uint16_t t) {
  char b[128]; uint32_t p, q; int n, x, y; Rect r; uint16_t f;
  switch (t) {
    // fonts
    case 0xA163: ret(win.font); break;                                                   // FntGetFont
    case 0xA164: n = win.font; win.font = a8(); ret(n); break;                           // FntSetFont
    case 0xA166: ret(font_baseline(win.font)); break;
    case 0xA167: case 0xA168: ret(font_height(win.font)); break;                         // FntCharHeight, FntLineHeight
    case 0xA169: ret(font_char_width(win.font, 'n')); break;
    case 0xA16A: ret(font_char_width(win.font, a8())); break;                            // FntCharWidth
    case 0xA16B: case 0xA16E: p = a32(); n = text_arg(b, sizeof b, p, a16()); ret(font_width(win.font, b, n)); break;
    case 0xA16C: ret(font_height(win.font) - font_baseline(win.font)); break;
    case 0xA16D: { p = a32(); q = a32(); uint32_t lp = a32(), fp = a32(); int max = (int16_t)mem_r16(q), len = (int16_t)mem_r16(lp), w = 0;  // FntCharsInWidth
      for (n = 0; n < len; n++) { uint8_t c = mem_r8(p + n); int k = font_char_width(win.font, c); if (!c || c == '\n' || w + k > max) break; w += k; }
      mem_w8(fp, n == len || !mem_r8(p + n)); mem_w16(lp, n); mem_w16(q, w); ret(0); break; }
    // windows
    case 0xA33E: { n = a8(); a32(); a32(); p = a32(); q = a32();                         // WinScreenMode: 1, 2 and 4 bit greys
      if (n == 3) { int d = p ? mem_r32(p) : 4; ret(d == 1 || d == 2 || d == 4 ? 0 : 0x0D01); break; }
      if (p && n != 2) mem_w32(p, n == 4 ? 0x0B : 4);
      if (q && n != 2) mem_w8(q, 0);
      ret(0); break; }
    case 0xA44E: p = a32(); for (n = 0; n < 3; n++) { q = a32(); if (q) mem_w16(q, mem_r16(p + n * 2)); } ret(0); break;  // BmpGetDimensions
    case 0xA1FD: p = win_current(); win_set(a32()); ret(p); break;                       // WinSetDrawWindow
    case 0xA1FE: ret(win_current()); break;
    case 0xA200: ret(s_display); break;
    case 0xA1F7: x = a16(); y = a16(); a8(); q = a32();                                  // WinCreateOffscreenWindow
      p = ptr_new(40 + canvas_bytes(x, y));
      mem_w16(q, p ? 0 : 0x0102);
      if (p) { mem_fill(p, 0, 40 + canvas_bytes(x, y)); mem_w16(p, x); mem_w16(p + 2, y); rect_put(p + W_BOUNDS, (Rect){0, 0, x, y}); mem_w32(p + W_BITS, p + 40); }
      ret(p); break;
    case 0xA1F8: p = a32(); a8(); if (win_current() == p) win_set(NOWIN); ptr_free(p); ret(0); break;
    case 0xA20B: p = a32(); mem_w16(p, SCR_W); mem_w16(a32(), SCR_H); ret(0); break;     // WinGetDisplayExtent
    case 0xA20C: p = a32(); r = rect_get(s_draw + W_BOUNDS); mem_w16(p, r.w); mem_w16(a32(), r.h); ret(0); break;
    case 0xA20F: p = a32(); r = win.dst->clip; r.x -= win.ox; r.y -= win.oy; rect_put(p, r); ret(0); break;
    case 0xA210: r = rect_get(a32()); mem_w16(s_draw + W_CLIP, r.x); mem_w16(s_draw + W_CLIP + 2, r.y);  // WinSetClip
      mem_w16(s_draw + W_CLIP + 4, r.x + r.w - 1); mem_w16(s_draw + W_CLIP + 6, r.y + r.h - 1); win_set(s_draw); ret(0); break;
    case 0xA211: mem_fill(s_draw + W_CLIP, 0, 8); win_set(s_draw); ret(0); break;        // WinResetClip
    case 0xA209: { p = a32(); q = a32(); r = rect_get(a32()); x = (int16_t)a16(); y = (int16_t)a16(); a8();  // WinCopyRectangle
      uint32_t was = s_draw; if (!p) p = was; if (!q) q = was;
      win_set(p); Canvas src = *win.dst; r.x += win.ox; r.y += win.oy;
      win_set(q); gfx_blit(&win, x, y, &src, r); win_set(was); ret(0); break; }
    // lines and rectangles
    case 0xA213: case 0xA214: case 0xA215: case 0xA216: case 0xA217:
      x = (int16_t)a16(); y = (int16_t)a16(); n = (int16_t)a16();
      gfx_line(&win, x, y, n, (int16_t)a16(), t == 0xA216 ? OP_INVERT : t == 0xA217 ? OP_PATTERN : OP_SET, t == 0xA215 ? win.back : t == 0xA214 ? 8 : win.fore);
      ret(0); break;
    case 0xA218: case 0xA219: case 0xA21A: case 0xA229: r = rect_get(a32()); n = a16();
      gfx_fill(&win, r, t == 0xA21A ? OP_INVERT : t == 0xA229 ? OP_PATTERN : OP_SET, t == 0xA219 ? win.back : win.fore, n);
      ret(0); break;
    case 0xA21B: case 0xA21C: case 0xA21D: case 0xA21E: f = a16(); r = rect_get(a32());
      win_frame(r, f, t == 0xA21E ? OP_INVERT : OP_SET, t == 0xA21D ? win.back : t == 0xA21C ? 8 : win.fore);
      ret(0); break;
    case 0xA220: case 0xA221: case 0xA222: case 0xA22A: p = a32(); n = text_arg(b, sizeof b, p, a16()); x = (int16_t)a16(); y = (int16_t)a16();
      if (t == 0xA222) gfx_fill(&win, (Rect){x, y, font_width(win.font, b, n), font_height(win.font)}, OP_INVERT, 0, 0);
      else gfx_text(&win, b, n, x, y, t == 0xA220 ? win.fore : win.back, t == 0xA22A ? win.fore : win.back);
      ret(0); break;
    case 0xA223: mem_write(a32(), win.pattern, 8); ret(0); break;                        // WinGetPattern
    case 0xA224: mem_read(a32(), win.pattern, 8); ret(0); break;                         // WinSetPattern
    case 0xA225: n = win.underline; win.underline = a8(); ret(n); break;
    case 0xA226: p = a32(); x = (int16_t)a16(); win_bitmap(p, x, (int16_t)a16()); ret(0); break;  // WinDrawBitmap
    default: return false;
  }
  return true;
}
