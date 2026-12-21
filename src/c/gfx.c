#include "gfx.h"
#include <stdlib.h>
#include <string.h>
#include "font_data.h"

bool gfx_dirty;

uint16_t canvas_bytes(int w, int h) { return (w + 1) / 2 * h; }
void canvas_init(Canvas *c, uint8_t *bits, int w, int h) {
  *c = (Canvas){bits, w, h, {0, 0, w, h}};
}
uint8_t canvas_get(const Canvas *c, int x, int y) {
  if (x < 0 || y < 0 || x >= c->w || y >= c->h) return 0;
  uint8_t b = c->bits[y * ((c->w + 1) / 2) + x / 2];
  return x & 1 ? b & 15 : b >> 4;
}
Rect rect_and(Rect a, Rect b) {
  int x = a.x > b.x ? a.x : b.x, y = a.y > b.y ? a.y : b.y;
  int r = a.x + a.w < b.x + b.w ? a.x + a.w : b.x + b.w, m = a.y + a.h < b.y + b.h ? a.y + a.h : b.y + b.h;
  return (Rect){x, y, r > x ? r - x : 0, m > y ? m - y : 0};
}

static void put(Gfx *g, int x, int y, GfxOp op, uint8_t color) {  // canvas coordinates, already clipped
  uint8_t *b = &g->dst->bits[y * ((g->dst->w + 1) / 2) + x / 2];
  uint8_t old = x & 1 ? *b & 15 : *b >> 4;
  if (op == OP_INVERT) color = 15 - old;
  else if (op == OP_PATTERN) color = g->pattern[y & 7] >> (7 - (x & 7)) & 1 ? g->fore : g->back;
  *b = x & 1 ? (*b & 0xF0) | color : (*b & 15) | color << 4;
}
void gfx_pixel(Gfx *g, int x, int y, GfxOp op, uint8_t color) {
  x += g->ox; y += g->oy;
  const Rect *c = &g->dst->clip;
  if (x < c->x || y < c->y || x >= c->x + c->w || y >= c->y + c->h) return;
  gfx_dirty = true;
  put(g, x, y, op, color);
}

// How far a corner row is cut in, for a circle of radius rad.
static int inset(int row, int h, int rad) {
  int d = row < rad ? rad - row : row >= h - rad ? row - (h - rad) + 1 : 0;
  if (!d) return 0;
  int k = 0;
  while (k < rad && (2 * (rad - k) - 1) * (2 * (rad - k) - 1) + (2 * d - 1) * (2 * d - 1) > 4 * rad * rad) k++;
  return k;
}
static int fit(int rad, Rect r) {
  int m = (r.w < r.h ? r.w : r.h) / 2;
  return rad > m ? m : rad;
}

void gfx_fill(Gfx *g, Rect r, GfxOp op, uint8_t color, int radius) {
  radius = fit(radius, r);
  Rect c = rect_and((Rect){r.x + g->ox, r.y + g->oy, r.w, r.h}, g->dst->clip);
  if (!c.w || !c.h) return;
  gfx_dirty = true;
  for (int y = c.y; y < c.y + c.h; y++) {
    int k = inset(y - g->oy - r.y, r.h, radius);
    int a = r.x + g->ox + k, b = r.x + g->ox + r.w - k;
    if (a < c.x) a = c.x;
    if (b > c.x + c.w) b = c.x + c.w;
    if (op == OP_SET && b - a > 3) {  // whole bytes at once
      uint8_t *row = g->dst->bits + y * ((g->dst->w + 1) / 2);
      if (a & 1) put(g, a++, y, op, color);
      if (b & 1) put(g, --b, y, op, color);
      memset(row + a / 2, color * 17, (b - a) / 2);
    } else for (int x = a; x < b; x++) put(g, x, y, op, color);
  }
}

void gfx_frame(Gfx *g, Rect r, int width, int radius, GfxOp op, uint8_t color) {
  if (!width) return;
  Rect o = {r.x - width, r.y - width, r.w + 2 * width, r.h + 2 * width};
  int ro = fit(radius, o), ri = fit(radius > width ? radius - width : 0, r);
  for (int y = 0; y < o.h; y++) {
    int k = inset(y, o.h, ro), iy = y - width;
    int a = o.x + k, b = o.x + o.w - k;
    if (iy < 0 || iy >= r.h) { for (int x = a; x < b; x++) gfx_pixel(g, x, o.y + y, op, color); continue; }
    int ki = inset(iy, r.h, ri), ia = r.x + ki, ib = r.x + r.w - ki;
    for (int x = a; x < ia; x++) gfx_pixel(g, x, o.y + y, op, color);
    for (int x = ib; x < b; x++) gfx_pixel(g, x, o.y + y, op, color);
  }
}

void gfx_line(Gfx *g, int x1, int y1, int x2, int y2, GfxOp op, uint8_t color) {
  int dx = abs(x2 - x1), dy = -abs(y2 - y1), sx = x1 < x2 ? 1 : -1, sy = y1 < y2 ? 1 : -1, e = dx + dy;
  for (;;) {
    gfx_pixel(g, x1, y1, op, color);
    if (x1 == x2 && y1 == y2) return;
    int e2 = 2 * e;
    if (e2 >= dy) { e += dy; x1 += sx; }
    if (e2 <= dx) { e += dx; y1 += sy; }
  }
}

// ---- text: one typeface, with bold (smeared) and double-size (large) variants ----
static bool is_big(int f) { return f == FONT_LED; }
static bool is_tall(int f) { return f == FONT_LARGE || f == FONT_LARGE_BOLD; }
static bool is_bold(int f) { return f == FONT_BOLD || f == FONT_LARGE_BOLD; }
int font_height(int f) { return is_big(f) ? 20 : is_tall(f) ? 15 : 11; }
int font_baseline(int f) { return is_big(f) ? 16 : is_tall(f) ? 12 : 8; }
static const uint8_t *glyph(uint8_t c) { return FONT_GLYPHS[c >= 32 && c < 127 ? c - 32 : '?' - 32]; }
int font_char_width(int f, uint8_t c) {
  if (c < 32) return 0;
  int w = glyph(c)[0];
  return is_big(f) ? w * 2 + 2 : w + 1 + is_bold(f) + is_tall(f);
}
int font_width(int f, const char *s, int len) {
  int w = 0;
  while (len-- > 0) w += font_char_width(f, *s++);
  return w;
}

int gfx_text(Gfx *g, const char *s, int len, int x, int y, uint8_t fore, int back) {
  int f = g->font, h = font_height(f), start = x;
  for (; len-- > 0; s++) {
    int adv = font_char_width(f, *s);
    if (!adv) continue;
    if (back >= 0) gfx_fill(g, (Rect){x, y, adv, h}, OP_SET, back, 0);
    const uint8_t *gl = glyph(*s);
    for (int row = 0; row < h - 1; row++) {
      // Large text stretches the 9 rows over 13; LED-size text doubles them.
      int src = is_big(f) ? row / 2 : is_tall(f) ? row * 9 / 13 : row;
      if (src >= 9) break;
      uint8_t bits = gl[1 + src];
      for (int col = 0; bits; col++, bits <<= 1) if (bits & 0x80) {
        if (is_big(f)) { gfx_pixel(g, x + col * 2, y + 1 + row, OP_SET, fore); gfx_pixel(g, x + col * 2 + 1, y + 1 + row, OP_SET, fore); continue; }
        gfx_pixel(g, x + col, y + 1 + row, OP_SET, fore);
        if (is_bold(f)) gfx_pixel(g, x + col + 1, y + 1 + row, OP_SET, fore);
      }
    }
    x += adv;
  }
  if (g->underline && x > start) gfx_line(g, start, y + font_baseline(f) + 1, x - 1, y + font_baseline(f) + 1, OP_SET, fore);
  return x - start;
}

void gfx_blit(Gfx *d, int dx, int dy, const Canvas *src, Rect r) {
  bool same = d->dst->bits == src->bits;
  bool up = same && dy + d->oy > r.y, left = same && dy + d->oy == r.y && dx + d->ox > r.x;
  for (int i = 0; i < r.h; i++) {
    int y = up ? r.h - 1 - i : i;
    for (int j = 0; j < r.w; j++) {
      int x = left ? r.w - 1 - j : j;
      gfx_pixel(d, dx + x, dy + y, OP_SET, canvas_get(src, r.x + x, r.y + y));
    }
  }
}
