// Forms, controls, fields, lists, tables, menus and alerts.
#include "os.h"
#include <string.h>

enum { O_FIELD, O_CONTROL, O_LIST, O_TABLE, O_BITMAP, O_LINE, O_FRAME, O_RECT, O_LABEL, O_TITLE, O_POPUP, O_GRAFFITI, O_GADGET, O_SCROLL };
enum { C_BUTTON, C_PUSH, C_CHECK, C_POPUP, C_SELECTOR, C_REPEAT };
// Form offsets (the window comes first)
enum { F_BOUNDS = 10, F_FRAME = 30, F_ID = 40, F_ATTR = 42, F_BEHIND = 46, F_HANDLER = 50, F_FOCUS = 54, F_MENU = 60, F_COUNT = 62, F_OBJS = 64 };
#define SAVE_BEHIND 0x08000000u
#define NONE 0xFFFF
#define MAX_FORMS 6

static uint32_t s_forms[MAX_FORMS], s_active, s_scratch, s_menu_id;
static bool visible(uint32_t f) { return mem_r32(f + F_ATTR) & 0x02000000u; }
static void set_visible(uint32_t f, bool v) { uint32_t a = mem_r32(f + F_ATTR); mem_w32(f + F_ATTR, v ? a | 0x02000000u : a & ~0x02000000u); }

static int obj_type(uint32_t f, int i) { return mem_r8(mem_r32(f + F_OBJS) + i * 6); }
static uint32_t obj_ptr(uint32_t f, int i) { return mem_r32(mem_r32(f + F_OBJS) + i * 6 + 2); }
static int obj_count(uint32_t f) { return mem_r16(f + F_COUNT); }
static uint16_t obj_id(uint32_t f, int i) {
  int t = obj_type(f, i); uint32_t o = obj_ptr(f, i);
  if (t == O_BITMAP) return mem_r16(o + 6);
  return t == O_TITLE || t == O_POPUP || t == O_GRAFFITI || t == O_LINE || t == O_FRAME || t == O_RECT ? NONE : mem_r16(o);
}
static int obj_find(uint32_t f, uint16_t id) { for (int i = 0; i < obj_count(f); i++) if (obj_id(f, i) == id) return i; return NONE; }
static uint32_t form_by_id(uint16_t id) { for (int i = 0; i < MAX_FORMS; i++) if (s_forms[i] && mem_r16(s_forms[i] + F_ID) == id) return s_forms[i]; return 0; }
// Attribute word and its "usable" bit, per type.
static uint32_t attr_at(int t, uint32_t o) { return t == O_CONTROL ? o + 14 : t == O_FIELD || t == O_LIST || t == O_TABLE ? o + 10 : t == O_LABEL ? o + 6 : t == O_BITMAP ? o : t == O_GADGET ? o + 2 : 0; }
static uint16_t usable_bit(int t) { return t == O_TABLE ? 0x4000 : 0x8000; }
static bool usable(int t, uint32_t o) { uint32_t a = attr_at(t, o); return !a || t == O_TABLE || (mem_r16(a) & usable_bit(t)); }
static Rect obj_rect(int t, uint32_t o) {
  if (t == O_CONTROL || t == O_FIELD || t == O_LIST || t == O_TABLE) return rect_get(o + 2);
  if (t == O_GADGET) return rect_get(o + 4);
  if (t == O_LABEL) return (Rect){mem_r16(o + 2), mem_r16(o + 4), 0, 0};
  if (t == O_BITMAP) return (Rect){mem_r16(o + 2), mem_r16(o + 4), 0, 0};
  return (Rect){0, 0, 0, 0};
}
static bool inside(Rect r, int x, int y) { return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h; }

static int text_at(uint32_t p, int x, int y, int maxw) {  // one line, clipped to maxw
  char b[96]; mem_gets(p, b, sizeof b); int n = strcspn(b, "\n");
  while (n && maxw > 0 && font_width(win.font, b, n) > maxw) n--;
  return gfx_text(&win, b, n, x, y, win.fore, -1);
}
static int text_w(uint32_t p) { char b[96]; mem_gets(p, b, sizeof b); return font_width(win.font, b, strlen(b)); }

// ---- saving what is behind a dialog, menu or pop-up list ----
static uint32_t save_behind(Rect r) {  // screen coordinates
  r = rect_and(r, (Rect){0, 0, SCR_W, SCR_H});
  uint32_t p = ptr_new(8 + canvas_bytes(r.w, r.h));
  if (!p) return 0;
  rect_put(p, r);
  Canvas c; canvas_init(&c, guest_ram + (p + 8 - RAM_BASE), r.w, r.h);
  Gfx g = {.dst = &c}; gfx_blit(&g, 0, 0, &screen, r);
  return p;
}
static void restore_behind(uint32_t p, Rect fallback) {
  Canvas dst = screen; dst.clip = (Rect){0, 0, SCR_W, SCR_H}; Gfx g = {.dst = &dst};
  if (p) {
    Rect r = rect_get(p); Canvas c; canvas_init(&c, guest_ram + (p + 8 - RAM_BASE), r.w, r.h);
    gfx_blit(&g, r.x, r.y, &c, (Rect){0, 0, r.w, r.h}); ptr_free(p);
  } else {  // no memory to save it: blank the area and ask the form to repaint
    gfx_fill(&g, fallback, OP_SET, 0, 0);
    Event e = {.type = EV_FRM_UPDATE}; if (s_active) { ev_put16(&e, 0, mem_r16(s_active + F_ID)); os_post(&e); }
  }
}

// ---- drawing objects ----
static void ctl_draw(uint32_t c) {
  uint16_t a = mem_r16(c + 14); if (!(a & 0x8000)) return;
  Rect r = rect_get(c + 2); int style = mem_r8(c + 16), font = win.font; bool on = a & 0x2000;
  uint32_t text = mem_r32(c + 10); win.font = mem_r8(c + 17);
  gfx_fill(&win, r, OP_SET, 0, 0);
  int ty = r.y + (r.h - font_height(win.font)) / 2;
  if (style == C_CHECK) {
    Rect k = {r.x + 2, r.y + (r.h - 8) / 2, 8, 8}; gfx_frame(&win, k, 1, 1, OP_SET, 15);
    if (on) { gfx_line(&win, k.x + 1, k.y + 4, k.x + 3, k.y + 6, OP_SET, 15); gfx_line(&win, k.x + 3, k.y + 6, k.x + 7, k.y + 1, OP_SET, 15); gfx_line(&win, k.x + 3, k.y + 5, k.x + 7, k.y, OP_SET, 15); }
    if (text) text_at(text, r.x + 15, ty, r.w - 15);
  } else if (style == C_POPUP) {
    for (int i = 0; i < 4; i++) gfx_line(&win, r.x + 2 + i, r.y + r.h / 2 - 2 + i, r.x + 8 - i, r.y + r.h / 2 - 2 + i, OP_SET, 15);
    if (text) text_at(text, r.x + 12, ty, r.w - 12);
  } else {
    int rad = style == C_PUSH ? 0 : style == C_SELECTOR ? 0 : 4;
    if ((a >> 8 & 0x07) || style == C_PUSH) gfx_frame(&win, r, 1, rad, OP_SET, style == C_SELECTOR ? 8 : 15);
    if (on && style == C_PUSH) gfx_fill(&win, r, OP_SET, 15, 0);
    uint8_t fore = win.fore; if (on && style == C_PUSH) win.fore = 0;
    if (text) { int w = text_w(text); text_at(text, w < r.w ? r.x + (r.w - w + 1) / 2 : r.x, ty, r.w); }
    win.fore = fore;
  }
  win.font = font;
}

// Field text: number of characters on the line starting at off (word wrap; newline included).
static int fld_line(const char *s, int len, int off, int w) {
  int i = off, x = 0, space = -1;
  for (; i < len; i++) {
    if (s[i] == '\n') return i + 1 - off;
    x += font_char_width(win.font, s[i]);
    if (x > w) return (space > off ? space : i > off ? i : i + 1) - off;
    if (s[i] == ' ') space = i + 1;
  }
  return i - off;
}
static uint32_t fld_text(uint32_t f) { uint32_t h = mem_r32(f + 16); return h ? handle_ptr(h) : mem_r32(f + 12); }
static int fld_len(uint32_t f) { uint32_t p = fld_text(f); return p ? (int)mem_strlen(p) : 0; }
#define FIELD_CAP 512
static int fld_load(uint32_t f, char *b) { uint32_t p = fld_text(f); if (!p) { *b = 0; return 0; } mem_gets(p, b, FIELD_CAP); return strlen(b); }
static void fld_draw(uint32_t f) {
  uint16_t a = mem_r16(f + 10); if (!(a & 0x8000)) return;
  static char b[FIELD_CAP]; int len = fld_load(f, b), font = win.font; Rect r = rect_get(f + 2);
  win.font = mem_r8(f + 38); int lh = font_height(win.font), off = 0, y = r.y, ins = (int16_t)mem_r16(f + 30);
  bool focus = s_active && mem_r16(s_active + F_FOCUS) != NONE && obj_ptr(s_active, mem_r16(s_active + F_FOCUS)) == f;
  gfx_fill(&win, r, OP_SET, 0, 0);
  int align = a & 3;
  do {
    int n = fld_line(b, len, off, r.w), show = n; while (show && b[off + show - 1] == '\n') show--;
    int w = font_width(win.font, b + off, show), x = r.x + (align == 1 ? (r.w - w) / 2 : align == 2 ? r.w - w : 0);  // 0 left, 1 centre, 2 right
    gfx_text(&win, b + off, show, x, y, win.fore, -1);
    if (focus && ins >= off && (ins < off + n || off + n >= len)) { int cx = x + font_width(win.font, b + off, ins - off); gfx_line(&win, cx, y, cx, y + lh - 1, OP_SET, 15); }
    if (a & 0x3000) for (int i = r.x + (y & 1); i < r.x + r.w; i += 2) gfx_pixel(&win, i, y + lh - 1, OP_SET, 8);  // dotted underline
    off += n; y += lh;
  } while (y + lh <= r.y + r.h && (off < len || (a & 0x3000)));
  win.font = font;
}
static void fld_set_len(uint32_t f) { int n = fld_len(f); mem_w16(f + 24, n); mem_w16(f + 28 + 2, n); mem_w16(f + 32, n); }
static bool fld_insert(uint32_t f, const char *s, int n) {
  static char b[FIELD_CAP]; int len = fld_load(f, b), ins = (int16_t)mem_r16(f + 30), max = mem_r16(f + 28);
  if (ins > len) ins = len;
  if (len + n > max || len + n >= FIELD_CAP) return false;
  uint32_t h = mem_r32(f + 16);
  if (!h) { h = handle_new(len + n + 1); mem_w32(f + 16, h); } else if (!handle_resize(h, len + n + 1)) return false;
  if (!h) return false;
  memmove(b + ins + n, b + ins, len - ins + 1); memcpy(b + ins, s, n);
  mem_write(handle_ptr(h), b, len + n + 1);
  mem_w32(f + 12, handle_ptr(h)); mem_w16(f + 24, len + n); mem_w16(f + 30, ins + n); mem_w16(f + 32, ins + n);
  mem_w16(f + 10, mem_r16(f + 10) | 0x0400);  // dirty
  return true;
}
static void fld_delete(uint32_t f, int from, int to) {
  static char b[FIELD_CAP]; int len = fld_load(f, b); if (to > len) to = len; if (from < 0 || from >= to) return;
  memmove(b + from, b + to, len - to + 1); mem_write(fld_text(f), b, len - (to - from) + 1);
  mem_w16(f + 24, len - (to - from)); mem_w16(f + 30, from); mem_w16(f + 32, from); mem_w16(f + 10, mem_r16(f + 10) | 0x0400);
}

static int lst_rows(uint32_t l) { return rect_get(l + 2).h / font_height(mem_r8(l + 22)); }
static uint32_t lst_item(uint32_t l, int i) { uint32_t t = mem_r32(l + 12); return t ? mem_r32(t + i * 4) : 0; }
static void lst_draw(uint32_t l, Rect r, bool frame) {  // items with a draw callback are painted later
  int font = win.font, n = mem_r16(l + 16), sel = (int16_t)mem_r16(l + 18), top = (int16_t)mem_r16(l + 20);
  win.font = mem_r8(l + 22); int lh = font_height(win.font), rows = r.h / lh;
  gfx_fill(&win, r, OP_SET, 0, 0); if (frame) gfx_frame(&win, r, 1, 0, OP_SET, 15);
  for (int i = 0; i < rows && top + i < n; i++) {
    bool on = top + i == sel; Rect c = {r.x, r.y + i * lh, r.w, lh};
    if (on) gfx_fill(&win, c, OP_SET, 15, 0);
    uint32_t t = mem_r32(l + 28) ? 0 : lst_item(l, top + i);
    uint8_t fore = win.fore; if (on) win.fore = 0;
    if (t) text_at(t, c.x + 2, c.y, c.w - 4);
    win.fore = fore;
  }
  if (top > 0) gfx_line(&win, r.x + r.w - 5, r.y + 3, r.x + r.w - 2, r.y + 3, OP_SET, 8);
  if (top + rows < n) gfx_line(&win, r.x + r.w - 5, r.y + r.h - 3, r.x + r.w - 2, r.y + r.h - 3, OP_SET, 8);
  win.font = font;
}

// Tables: header 34 bytes, embedded field 40, columns 18 each, rows 12 each, cells 8 each.
enum { T_COLS = 12, T_ROWS = 14, T_CUR = 16, T_TOP = 20, T_COLP = 22, T_ROWP = 26, T_CELLP = 30 };
static uint32_t tcol(uint32_t t, int c) { return mem_r32(t + T_COLP) + c * 18; }
static uint32_t trow(uint32_t t, int r) { return mem_r32(t + T_ROWP) + r * 12; }
static uint32_t tcell(uint32_t t, int r, int c) { return mem_r32(t + T_CELLP) + (r * mem_r16(t + T_COLS) + c) * 8; }
#define ROW_USABLE 0x8000
#define ROW_INVALID 0x2000
static bool col_on(uint32_t t, int c) { return mem_r16(tcol(t, c) + 2) & 0x8000; }
static bool row_on(uint32_t t, int r) { return mem_r16(trow(t, r) + 8) & ROW_USABLE; }
static Rect tbl_cell(uint32_t t, int row, int col) {
  Rect b = rect_get(t + 2); int x = b.x, y = b.y;
  for (int r = mem_r16(t + T_TOP); r < row; r++) if (row_on(t, r)) y += mem_r16(trow(t, r) + 2);
  for (int c = 0; c < col; c++) if (col_on(t, c)) x += mem_r16(tcol(t, c)) + mem_r16(tcol(t, c) + 4);
  return (Rect){x, y, mem_r16(tcol(t, col)), mem_r16(trow(t, row) + 2)};
}
static void tbl_draw_cell(uint32_t t, int r, int c) {
  uint32_t it = tcell(t, r, c), p = mem_r32(it + 4); Rect b = tbl_cell(t, r, c); int font = win.font, style = mem_r8(it);
  gfx_fill(&win, b, OP_SET, 0, 0); win.font = mem_r8(it + 1);
  char s[12]; int v = (int16_t)mem_r16(it + 2), n = 0;
  if (style == 0) { Rect k = {b.x + 1, b.y + 2, 7, 7}; gfx_frame(&win, k, 1, 0, OP_SET, 15); if (v) gfx_fill(&win, (Rect){k.x + 1, k.y + 1, 5, 5}, OP_SET, 15, 0); }
  else if (style == 3) { if (p) { int x = text_at(p, b.x, b.y, b.w); text_at(s_scratch + 60, b.x + x, b.y, 0); } }
  else if (style == 4) { bool neg = v < 0; if (neg) v = -v; do s[11 - n++] = '0' + v % 10; while (v /= 10); if (neg) s[11 - n++] = '-'; gfx_text(&win, s + 12 - n, n, b.x + b.w - font_width(win.font, s + 12 - n, n), b.y, 15, -1); }
  else if (style == 5) { if (p) text_at(lst_item(p, v), b.x + 10, b.y, b.w - 10); }
  win.font = font;
}

// ---- painting with guest callbacks: lists and custom table cells, one call at a time ----
static struct { uint32_t obj; uint8_t is_table; int16_t i; } s_paint[6]; static int s_paint_n;
static void paint_next(uint32_t *ctx, uint32_t result) {
  while (s_paint_n && !cpu.stop) {
    uint32_t o = s_paint[0].obj; int i = s_paint[0].i++;
    if (s_paint[0].is_table) {
      int cols = mem_r16(o + T_COLS), rows = mem_r16(o + T_ROWS), r = i / (cols ? cols : 1), c = cols ? i % cols : 0;
      if (cols && r < rows) {
        uint32_t fn = mem_r32(tcol(o, c) + 6); int st = mem_r8(tcell(o, r, c));
        if (!row_on(o, r) || !col_on(o, c) || !fn || (st != 1 && st < 10)) continue;
        rect_put(s_scratch, tbl_cell(o, r, c));
        os_call(fn, (uint32_t[]){o, r, c, s_scratch}, (uint8_t[]){4, 2, 2, 4}, 4, paint_next, ctx); return;
      }
    } else {
      int top = (int16_t)mem_r16(o + 20), n = mem_r16(o + 16), rows = lst_rows(o), lh = font_height(mem_r8(o + 22));
      if (i < rows && top + i < n) {
        Rect b = rect_get(o + 2); rect_put(s_scratch, (Rect){b.x, b.y + i * lh, b.w, lh});
        os_call(mem_r32(o + 28), (uint32_t[]){top + i, s_scratch, mem_r32(o + 12)}, (uint8_t[]){2, 4, 4}, 3, paint_next, ctx); return;
      }
    }
    memmove(s_paint, s_paint + 1, sizeof s_paint - sizeof *s_paint); s_paint_n--;
  }
  if (ctx) ret(ctx[0]);
}
static void paint_later(uint32_t o, bool table) { if (s_paint_n < 6) { s_paint[s_paint_n].obj = o; s_paint[s_paint_n].is_table = table; s_paint[s_paint_n++].i = 0; } }
static void paint_run(uint32_t result) { uint32_t ctx[4] = {result}; ret(result); if (s_paint_n) paint_next(ctx, 0); }

static void tbl_draw(uint32_t t, bool all) {
  bool custom = false;
  for (int r = mem_r16(t + T_TOP); r < mem_r16(t + T_ROWS); r++) {
    uint32_t rp = trow(t, r); uint16_t fl = mem_r16(rp + 8);
    if (!(fl & ROW_USABLE) || !(all || (fl & ROW_INVALID))) continue;
    for (int c = 0; c < mem_r16(t + T_COLS); c++) if (col_on(t, c)) {
      if (mem_r32(tcol(t, c) + 6) && mem_r8(tcell(t, r, c)) == 1) custom = true; else tbl_draw_cell(t, r, c);
    }
    mem_w16(rp + 8, fl & ~ROW_INVALID);
  }
  if (custom) paint_later(t, true);
}

static void obj_draw(uint32_t f, int i) {
  int t = obj_type(f, i), font = win.font; uint32_t o = obj_ptr(f, i); Rect r;
  if (!usable(t, o)) return;
  switch (t) {
    case O_CONTROL: ctl_draw(o); break;
    case O_FIELD: fld_draw(o); break;
    case O_LIST: r = rect_get(o + 2); lst_draw(o, r, true); if (mem_r32(o + 28)) paint_later(o, false); break;
    case O_TABLE: tbl_draw(o, true); break;
    case O_BITMAP: { uint32_t b = prc_find(FOURCC('T', 'b', 'm', 'p'), mem_r16(o + 6), NULL); if (b) win_bitmap(b, (int16_t)mem_r16(o + 2), (int16_t)mem_r16(o + 4)); break; }
    case O_LABEL: {
      uint32_t p = mem_r32(o + 10); int y = (int16_t)mem_r16(o + 4); win.font = mem_r8(o + 8);
      while (p && !cpu.stop) { text_at(p, (int16_t)mem_r16(o + 2), y, 0); y += font_height(win.font); uint8_t c; while ((c = mem_r8(p)) && c != '\n' && !cpu.stop) p++; if (!c) break; p++; }
      break;
    }
    case O_TITLE: {  // our own look: a solid tab with a rule running to the edge
      uint32_t p = mem_r32(o + 8); if (!p) break;
      win.font = FONT_BOLD; int w = text_w(p), fw = rect_get(f + F_BOUNDS).w; bool modal = mem_r16(f + F_FRAME) & 0xFF;
      if (modal) { gfx_fill(&win, (Rect){0, 0, fw, 13}, OP_SET, 12, 0); win.fore = 0; text_at(p, (fw - w) / 2, 1, fw); }
      else { gfx_fill(&win, (Rect){0, 0, w + 10, 13}, OP_SET, 15, 3); gfx_fill(&win, (Rect){0, 11, fw, 2}, OP_SET, 15, 0); win.fore = 0; text_at(p, 5, 1, 0); }
      win.fore = 15; break;
    }
  }
  win.font = font;
}

// ---- forms ----
static uint32_t form_load(uint16_t id) {
  uint32_t size, res = prc_find(FOURCC('t', 'F', 'R', 'M'), id, &size), extra = 0;
  if (!res) { cpu_fault("missing form", id); return 0; }
  int n = mem_r16(res + F_COUNT); uint32_t objs = mem_r32(res + F_OBJS); if (!objs) objs = 68;
  for (int i = 0; i < n; i++) if (mem_r8(res + objs + i * 6) == O_LIST) extra += 4 * mem_r16(res + mem_r32(res + objs + i * 6 + 2) + 16);
  int slot = 0; while (slot < MAX_FORMS && s_forms[slot]) slot++;
  uint32_t f = slot < MAX_FORMS ? ptr_new(size + extra + 2) : 0;
  if (!f) { cpu_fault("no memory for form", id); return 0; }
  mem_copy(f, res, size); uint32_t vec = (f + size + 1) & ~1u;
  s_forms[slot] = f; mem_w32(f + F_OBJS, f + objs); mem_w32(f + F_BEHIND, 0); mem_w32(f + F_HANDLER, 0); mem_w16(f + F_FOCUS, NONE); mem_w32(f + 26, 0);
  mem_fill(f + 18, 0, 8);
  Rect b = rect_get(f + F_BOUNDS); mem_w16(f, b.w); mem_w16(f + 2, b.h); set_visible(f, false);
  for (int i = 0; i < n; i++) {
    uint32_t slotp = f + objs + i * 6 + 2, o = f + mem_r32(slotp); int t = mem_r8(slotp - 2); mem_w32(slotp, o);
    if (t == O_LABEL) mem_w32(o + 10, o + 14);
    else if (t == O_TITLE) mem_w32(o + 8, o + 12);
    else if (t == O_CONTROL) mem_w32(o + 10, o + 20);
    else if (t == O_FIELD) { mem_w32(o + 12, 0); mem_w32(o + 16, 0); mem_w32(o + 20, 0); mem_fill(o + 24, 0, 4); mem_fill(o + 30, 0, 8); }
    else if (t == O_LIST) {
      uint32_t s = o + 32; int k = mem_r16(o + 16); mem_w32(o + 12, k ? vec : 0); mem_w32(o + 28, 0);
      while (k--) { mem_w32(vec, s); vec += 4; s += mem_strlen(s) + 1; }
    } else if (t == O_TABLE) {
      int cols = mem_r16(o + T_COLS), rows = mem_r16(o + T_ROWS); uint32_t p = o + 74;
      mem_w32(o + T_COLP, p); p += cols * 18; mem_w32(o + T_ROWP, p); p += rows * 12; mem_w32(o + T_CELLP, p);
      for (int c = 0; c < cols; c++) { mem_w16(tcol(o, c) + 2, 0); mem_fill(tcol(o, c) + 6, 0, 12); }
      for (int r = 0; r < rows; r++) mem_w16(trow(o, r) + 8, ROW_USABLE | ROW_INVALID);
      mem_w16(o + T_CUR, NONE); mem_w16(o + T_TOP, 0);
    }
  }
  return f;
}
static Rect form_area(uint32_t f) { Rect r = rect_get(f + F_BOUNDS); int m = mem_r8(f + F_FRAME + 1) & 3 ? 4 : 0; return (Rect){r.x - m, r.y - m, r.w + 2 * m, r.h + 2 * m}; }
static void form_draw(uint32_t f) {
  win_set(f); Rect r = rect_get(f + F_BOUNDS); uint16_t frame = mem_r16(f + F_FRAME);
  if (!visible(f) && (mem_r32(f + F_ATTR) & SAVE_BEHIND) && !mem_r32(f + F_BEHIND)) mem_w32(f + F_BEHIND, save_behind(form_area(f)));
  gfx_fill(&win, (Rect){0, 0, r.w, r.h}, OP_SET, 0, 0);
  if (frame & 3) { win_set(0); gfx_frame(&win, r, 2, 3, OP_SET, 15); win_set(f); }
  set_visible(f, true);
  for (int i = 0; i < obj_count(f) && !cpu.stop; i++) obj_draw(f, i);
}
static void form_erase(uint32_t f) {
  if (!visible(f)) return;
  set_visible(f, false);
  uint32_t b = mem_r32(f + F_BEHIND); mem_w32(f + F_BEHIND, 0);
  if (mem_r32(f + F_ATTR) & SAVE_BEHIND) restore_behind(b, form_area(f));
  else { win_set(0); gfx_fill(&win, form_area(f), OP_SET, 0, 0); }
}
static void form_delete(uint32_t f) {
  form_erase(f); int found = 0;
  for (int i = 0; i < MAX_FORMS; i++) if (s_forms[i] == f) { s_forms[i] = 0; found = 1; }
  if (!found) return;
  for (int i = 0; i < obj_count(f); i++) if (obj_type(f, i) == O_FIELD) { uint32_t h = mem_r32(obj_ptr(f, i) + 16); if (h) handle_free(h); }
  if (s_active == f) s_active = 0;
  if (win_current() == f) win_set(0);
  ptr_free(f);
}
static void form_event(uint16_t type, uint16_t id) { Event e = {.type = type}; ev_put16(&e, 0, id); os_post(&e); }

// Fingers are blunt: find the control closest to a point, up to SNAP pixels away.
#define SNAP 10
static int gap(Rect r, int x, int y) {  // squared distance from a point to a rectangle
  int dx = x < r.x ? r.x - x : x >= r.x + r.w ? x - r.x - r.w + 1 : 0, dy = y < r.y ? r.y - y : y >= r.y + r.h ? y - r.y - r.h + 1 : 0;
  return dx * dx + dy * dy;
}

// ---- alerts ----
static struct { bool on; uint32_t res, saved; uint32_t sub[3]; Rect box, btn[4]; int n, press; bool slide; } s_al;
static uint32_t skip_str(uint32_t p) { return p + mem_strlen(p) + 1; }
static int alert_text(uint32_t p, char *b, int cap) {
  int n = 0; uint8_t c;
  while ((c = mem_r8(p++)) && n < cap - 1 && !cpu.stop) {
    if (c == '^' && mem_r8(p) >= '1' && mem_r8(p) <= '3') { uint32_t s = s_al.sub[mem_r8(p++) - '1']; if (s) { mem_gets(s, b + n, cap - n); n += strlen(b + n); } }
    else b[n++] = c;
  }
  b[n] = 0; return n;
}
static void alert_draw(void) {
  static char b[FIELD_CAP]; uint32_t title = s_al.res + 8, msg = skip_str(title); uint32_t was = win_current(); int font = win.font;
  win_set(0); win.font = FONT_BOLD; int len = alert_text(msg, b, sizeof b), lines = 0;
  for (int o = 0; o < len; lines++) o += fld_line(b, len, o, 140);
  int h = 13 + 6 + lines * 11 + 6 + 14 + 4; if (h > 152) h = 152;
  Rect r = s_al.box = (Rect){4, SCR_H - 4 - h, 152, h};
  s_al.saved = save_behind((Rect){r.x - 2, r.y - 2, r.w + 4, r.h + 4});
  gfx_fill(&win, r, OP_SET, 0, 3); gfx_frame(&win, r, 2, 4, OP_SET, 15); gfx_fill(&win, (Rect){r.x, r.y, r.w, 13}, OP_SET, 12, 0);
  win.fore = 0; text_at(title, r.x + (r.w - text_w(title)) / 2, r.y + 1, r.w); win.fore = 15;
  for (int o = 0, y = r.y + 19; o < len && y < r.y + h - 26; y += 11) { int n = fld_line(b, len, o, 140); gfx_text(&win, b + o, n - (b[o + n - 1] == '\n'), r.x + 6, y, 15, -1); o += n; }
  win.font = FONT_STD; uint32_t p = skip_str(msg); int x = r.x + 6; s_al.n = mem_r16(s_al.res + 4); if (s_al.n > 4) s_al.n = 4;
  for (int i = 0; i < s_al.n; i++, p = skip_str(p)) {
    int w = text_w(p) + 12; if (w < 30) w = 30;
    s_al.btn[i] = (Rect){x, r.y + r.h - 18, w, 13}; gfx_frame(&win, s_al.btn[i], 1, 4, OP_SET, 15); text_at(p, x + (w - text_w(p) + 1) / 2, s_al.btn[i].y + 1, w); x += w + 8;
  }
  win.font = font; win_set(was);
}
static void alert_run(void) {
  if (!s_al.on) {
    s_al.res = prc_find(FOURCC('T', 'a', 'l', 't'), a16(), NULL); if (!s_al.res) { ret(0); return; }
    s_al.on = true; s_al.press = -1; s_al.slide = false; alert_draw(); plat_beep(mem_r16(s_al.res));
  }
  Event e; int hit = -1; uint32_t was = win_current();
  while (hit < 0 && os_next(&e)) {
    if (e.type == EV_APP_STOP) { os_post(&e); hit = mem_r16(s_al.res + 6); break; }
    if (e.type == EV_KEY && (e.data[1] == '\n')) hit = mem_r16(s_al.res + 6);
    int over = -1, bd = SNAP * SNAP + 1; for (int i = 0; i < s_al.n; i++) { int d = gap(s_al.btn[i], e.x, e.y); if (d < bd) { bd = d; over = i; } }
    if ((e.type == EV_PEN_DOWN || e.type == EV_PEN_MOVE) && over != s_al.press && (e.type == EV_PEN_DOWN || s_al.slide)) {
      win_set(0); s_al.slide = true;
      if (s_al.press >= 0) gfx_fill(&win, s_al.btn[s_al.press], OP_INVERT, 0, 3);
      if (over >= 0) gfx_fill(&win, s_al.btn[over], OP_INVERT, 0, 3);
      s_al.press = over;
    }
    if (e.type == EV_PEN_UP) { if (s_al.slide) hit = over; s_al.slide = false; }
  }
  win_set(was);
  if (hit < 0) { os_block(0); return; }
  s_al.on = false; restore_behind(s_al.saved, (Rect){s_al.box.x - 2, s_al.box.y - 2, s_al.box.w + 4, s_al.box.h + 4}); memset(s_al.sub, 0, sizeof s_al.sub); ret(hit);
}

// ---- FrmHelp: a full-screen reader for a string resource ----
static struct { bool on; uint32_t text, saved; int top, lines; } s_hp;
#define HELP_ROWS 11
static int help_line(uint32_t p) { char b[90]; mem_gets(p, b, sizeof b); return fld_line(b, strlen(b), 0, 150); }
static void help_draw(void) {
  win_set(0); gfx_fill(&win, (Rect){0, 0, SCR_W, SCR_H}, OP_SET, 0, 0); gfx_fill(&win, (Rect){0, 0, SCR_W, 13}, OP_SET, 12, 0);
  win.font = FONT_BOLD; gfx_text(&win, "Tips", 4, 68, 1, 0, -1); win.font = FONT_STD;
  uint32_t p = s_hp.text; int i = 0;
  for (; mem_r8(p) && !cpu.stop; i++) {
    int n = help_line(p); char b[90]; mem_read(p, b, n);
    if (i >= s_hp.top && i < s_hp.top + HELP_ROWS) gfx_text(&win, b, n - (b[n - 1] == '\n'), 5, 16 + (i - s_hp.top) * 11, 15, -1);
    p += n;
  }
  s_hp.lines = i;
  gfx_frame(&win, (Rect){6, 143, 36, 13}, 1, 4, OP_SET, 15); gfx_text(&win, "Done", 4, 13, 144, 15, -1);
  if (s_hp.top) gfx_text(&win, "Up", 2, 100, 144, 15, -1);
  if (s_hp.top + HELP_ROWS < i) gfx_text(&win, "More", 4, 128, 144, 15, -1);
}
static void help_run(void) {
  int font = win.font; uint32_t was = win_current();
  if (!s_hp.on) {
    s_hp.text = prc_find(FOURCC('t', 'S', 'T', 'R'), a16(), NULL); if (!s_hp.text) { ret(0); return; }
    s_hp.on = true; s_hp.top = 0; s_hp.saved = save_behind((Rect){0, 0, SCR_W, SCR_H}); help_draw();
  }
  Event e; bool done = false;
  while (!done && os_next(&e)) {
    int move = 0;
    if (e.type == EV_APP_STOP) { os_post(&e); done = true; break; }
    if (e.type == EV_KEY) { if (e.data[1] == 11) move = -1; else if (e.data[1] == 12) move = 1; else if (e.data[1] == '\n') done = true; }
    if (e.type == EV_PEN_UP) { if (e.y >= 138) { if (e.x < 50) done = true; else move = e.x < 120 ? -1 : 1; } }
    if (move < 0 && s_hp.top) { s_hp.top -= HELP_ROWS; help_draw(); }
    if (move > 0 && s_hp.top + HELP_ROWS < s_hp.lines) { s_hp.top += HELP_ROWS; help_draw(); }
  }
  win.font = font; win_set(was);
  if (!done) { os_block(0); return; }
  s_hp.on = false; restore_behind(s_hp.saved, (Rect){0, 0, SCR_W, SCR_H}); ret(0);
}

// ---- menus: read in place from the MBAR resource (offsets are relative to it) ----
static struct { bool on; uint32_t res, saved; int cur, item; Rect box; } s_mn;
static uint32_t menu_at(int m) { return s_mn.res + 32 + m * 34; }
static uint32_t menu_item(int m, int i) { return s_mn.res + mem_r32(menu_at(m) + 30) + i * 8; }
static Rect menu_title(int m) { win.font = FONT_BOLD; int x = 3; for (int i = 0; i < m; i++) x += text_w(s_mn.res + mem_r32(menu_at(i) + 24)) + 10; return (Rect){x, 0, text_w(s_mn.res + mem_r32(menu_at(m) + 24)) + 10, 14}; }
static void menu_open(int m) {
  if (s_mn.saved || s_mn.cur >= 0) restore_behind(s_mn.saved, s_mn.box);
  s_mn.cur = m; s_mn.item = -1; int n = mem_r16(menu_at(m) + 28), w = 40;
  win.font = FONT_BOLD; for (int i = 0; i < n; i++) { int k = text_w(s_mn.res + mem_r32(menu_item(m, i) + 4)) + 14; if (k > w) w = k; }
  int x = menu_title(m).x; if (x + w > 158) x = 158 - w; if (x < 2) x = 2;
  s_mn.box = (Rect){0, 0, SCR_W, 18 + n * 12}; s_mn.saved = save_behind(s_mn.box);
  gfx_fill(&win, (Rect){0, 0, SCR_W, 14}, OP_SET, 0, 0); gfx_fill(&win, (Rect){0, 14, SCR_W, 1}, OP_SET, 15, 0);
  for (int i = 0; i < mem_r16(s_mn.res + 26); i++) { Rect t = menu_title(i); if (i == m) gfx_fill(&win, t, OP_SET, 15, 0); win.fore = i == m ? 0 : 15; text_at(s_mn.res + mem_r32(menu_at(i) + 24), t.x + 5, 2, 0); } win.fore = 15;
  Rect b = {x, 15, w, n * 12}; gfx_fill(&win, b, OP_SET, 0, 0); gfx_frame(&win, b, 1, 2, OP_SET, 15);
  for (int i = 0; i < n; i++) { uint32_t s = s_mn.res + mem_r32(menu_item(m, i) + 4); if (mem_r8(s) == '-') gfx_line(&win, x, 21 + i * 12, x + w - 1, 21 + i * 12, OP_SET, 8); else text_at(s, x + 6, 16 + i * 12, w); }
  s_mn.box.x = x; s_mn.box.w = w;  // hit area; repaint fallback covers only this
}
static bool on_title(int x, int y) {  // the title tab only: apps put buttons beside it
  uint32_t f = s_active; if (!f || (mem_r8(f + F_FRAME + 1) & 3) || y >= 13) return false;
  for (int i = 0; i < obj_count(f); i++) if (obj_type(f, i) == O_TITLE) {
    uint32_t p = mem_r32(obj_ptr(f, i) + 8); int font = win.font; win.font = FONT_BOLD; int w = p ? text_w(p) + 10 : 0; win.font = font;
    return x < w;
  }
  return false;
}
static void menu_run(void) {  // MenuHandleEvent(menu, event, errorP)
  a32(); uint32_t ev = a32(), err = a32();
  if (!s_mn.on) {
    bool key = mem_r16(ev) == EV_KEY && mem_r16(ev + 8) == 0x0105;
    bool tap = mem_r16(ev) == EV_PEN_DOWN && on_title((int16_t)mem_r16(ev + 4), (int16_t)mem_r16(ev + 6));
    s_mn.res = (key || tap) && s_menu_id ? prc_find(FOURCC('M', 'B', 'A', 'R'), s_menu_id, NULL) : 0;
    if (!s_mn.res || !mem_r16(s_mn.res + 26)) { if (err) mem_w16(err, 0); ret(0); return; }
    s_mn.on = true; s_mn.cur = -1; s_mn.saved = 0; int font = win.font; uint32_t was = win_current(); win_set(0); menu_open(0); win.font = font; win_set(was);
  }
  Event e; bool done = false; int pick = 0, font = win.font; uint32_t was = win_current(); win_set(0);
  while (!done && os_next(&e)) {
    if (e.type == EV_APP_STOP) { os_post(&e); done = true; break; }
    if (e.type == EV_KEY) { done = true; break; }
    if (e.type != EV_PEN_DOWN && e.type != EV_PEN_MOVE && e.type != EV_PEN_UP) continue;
    if (e.y < 14) { if (e.type != EV_PEN_UP) for (int i = 0; i < mem_r16(s_mn.res + 26); i++) if (i != s_mn.cur && inside(menu_title(i), e.x, e.y)) { menu_open(i); break; } continue; }
    int n = mem_r16(menu_at(s_mn.cur) + 28), i = inside((Rect){s_mn.box.x, 15, s_mn.box.w, n * 12}, e.x, e.y) ? (e.y - 15) / 12 : -1;
    if (i >= 0 && mem_r8(s_mn.res + mem_r32(menu_item(s_mn.cur, i) + 4)) == '-') i = -1;
    if (e.type == EV_PEN_UP) { if (i >= 0) pick = mem_r16(menu_item(s_mn.cur, i)); done = i >= 0 || s_mn.item == -2; s_mn.item = -1; continue; }
    if (i < 0 && e.type == EV_PEN_DOWN) s_mn.item = -2;
    else if (i != s_mn.item && i >= 0) { if (s_mn.item >= 0) gfx_fill(&win, (Rect){s_mn.box.x, 15 + s_mn.item * 12, s_mn.box.w, 12}, OP_INVERT, 0, 0); gfx_fill(&win, (Rect){s_mn.box.x, 15 + i * 12, s_mn.box.w, 12}, OP_INVERT, 0, 0); s_mn.item = i; }
  }
  win.font = font; win_set(was);
  if (!done) { os_block(0); return; }
  s_mn.on = false; restore_behind(s_mn.saved, (Rect){0, 0, SCR_W, s_mn.box.h});
  if (pick) form_event(EV_MENU, pick);
  if (err) mem_w16(err, 0);
  ret(1);
}

// ---- pen tracking and default event handling ----
static struct { uint8_t on; bool lit; uint32_t obj; int16_t row, col; Rect r; uint32_t saved; int prior; } s_tr;
enum { TR_NONE, TR_CONTROL, TR_LIST, TR_TABLE, TR_POPUP };
static void ctl_event(uint16_t type, uint32_t c, bool on) { Event e = {.type = type}; ev_put16(&e, 0, mem_r16(c)); ev_put32(&e, 2, c); e.data[6] = on; os_post(&e); }
static void ctl_set(uint32_t c, bool on) { uint16_t a = mem_r16(c + 14); mem_w16(c + 14, on ? a | 0x2000 : a & ~0x2000); }
static void group_select(uint32_t f, uint32_t c) {  // at most one push button in a group is on
  int g = mem_r8(c + 18); if (!g) return;
  for (int i = 0; i < obj_count(f); i++) if (obj_type(f, i) == O_CONTROL) { uint32_t o = obj_ptr(f, i); if (o != c && mem_r8(o + 18) == g && (mem_r16(o + 14) & 0x2000)) { ctl_set(o, false); if (visible(f)) ctl_draw(o); } }
}
static void light(bool on) { if (on != s_tr.lit) { gfx_fill(&win, s_tr.r, OP_INVERT, 0, s_tr.on == TR_CONTROL ? 3 : 0); s_tr.lit = on; } }

static uint32_t nearest_control(uint32_t f, int x, int y) {
  uint32_t best = 0; int bd = SNAP * SNAP + 1;
  for (int i = 0; i < obj_count(f); i++) if (obj_type(f, i) == O_CONTROL) {
    uint32_t o = obj_ptr(f, i); if (!usable(O_CONTROL, o)) continue;
    int d = gap(rect_get(o + 2), x, y); if (d < bd) { bd = d; best = o; }
  }
  return best;
}

static bool track(uint32_t f, bool released) {  // true when finished; released: the pen is already up on the control
  Event e; Rect fb = rect_get(f + F_BOUNDS); win_set(f);
  while (released || os_next(&e)) {
    if (released) { e = (Event){.type = EV_PEN_UP, .x = fb.x + s_tr.r.x + s_tr.r.w / 2, .y = fb.y + s_tr.r.y + s_tr.r.h / 2}; released = false; }
    if (e.type == EV_APP_STOP) { os_post(&e); if (s_tr.on == TR_POPUP) restore_behind(s_tr.saved, s_tr.r); s_tr.on = 0; return true; }
    if (e.type != EV_PEN_MOVE && e.type != EV_PEN_UP && e.type != EV_PEN_DOWN) continue;
    int x = e.x - fb.x, y = e.y - fb.y; bool in = inside(s_tr.r, x, y), up = e.type == EV_PEN_UP; uint32_t o = s_tr.obj;
    if (s_tr.on == TR_CONTROL) {  // the highlight follows the finger to the nearest control
      uint32_t c = nearest_control(f, x, y); in = c != 0;
      if (c && c != o) { light(false); s_tr.obj = o = c; s_tr.r = rect_get(c + 2); }
    }
    if (s_tr.on == TR_CONTROL || s_tr.on == TR_TABLE) {
      if (!up) { light(in); continue; }
      light(false); int kind = s_tr.on; s_tr.on = 0; if (!in) return true;
      if (kind == TR_TABLE) { Event s = {.type = EV_TBL_SELECT}; ev_put16(&s, 0, mem_r16(o)); ev_put32(&s, 2, o); ev_put16(&s, 6, s_tr.row); ev_put16(&s, 8, s_tr.col); mem_w16(o + T_CUR, s_tr.row); mem_w16(o + T_CUR + 2, s_tr.col); os_post(&s); return true; }
      int st = mem_r8(o + 16); bool on = mem_r16(o + 14) & 0x2000;
      if (st == C_CHECK) { on = !on; ctl_set(o, on); ctl_draw(o); } else if (st == C_PUSH) { on = true; ctl_set(o, true); group_select(f, o); ctl_draw(o); }
      if (st == C_POPUP) for (int i = 0; i < obj_count(f); i++) if (obj_type(f, i) == O_POPUP && mem_r16(obj_ptr(f, i)) == mem_r16(o)) {
        int k = obj_find(f, mem_r16(obj_ptr(f, i) + 2)); if (k == NONE) break;
        uint32_t l = obj_ptr(f, k); Rect r = rect_get(l + 2); if (r.y + r.h > fb.h) r.y = fb.h - r.h - 1;
        s_tr.on = TR_POPUP; s_tr.obj = l; s_tr.r = r; s_tr.row = mem_r16(o); s_tr.prior = (int16_t)mem_r16(l + 18);
        s_tr.saved = save_behind((Rect){r.x + fb.x - 1, r.y + fb.y - 1, r.w + 2, r.h + 2}); lst_draw(l, r, true); break;
      }
      if (s_tr.on) continue;
      ctl_event(EV_CTL_SELECT, o, on); return true;
    }
    // lists: follow the pen, choose on release
    int lh = font_height(mem_r8(o + 22)), top = (int16_t)mem_r16(o + 20), n = mem_r16(o + 16), i = in ? top + (y - s_tr.r.y) / lh : -1, rows = s_tr.r.h / lh;
    if (i >= n) i = -1;
    if (!up && !in && x >= s_tr.r.x && x < s_tr.r.x + s_tr.r.w) { if (y < s_tr.r.y && top > 0) top--; else if (y >= s_tr.r.y + s_tr.r.h && top + rows < n) top++; mem_w16(o + 20, top); }
    if (i >= 0) mem_w16(o + 18, i);
    lst_draw(o, s_tr.r, true);
    if (!up) continue;
    if (s_tr.on == TR_LIST) { s_tr.on = 0; if (mem_r32(o + 28)) paint_later(o, false); if (i >= 0) { Event s = {.type = EV_LST_SELECT}; ev_put16(&s, 0, mem_r16(o)); ev_put32(&s, 2, o); ev_put16(&s, 6, i); os_post(&s); } return true; }
    restore_behind(s_tr.saved, (Rect){s_tr.r.x + fb.x - 1, s_tr.r.y + fb.y - 1, s_tr.r.w + 2, s_tr.r.h + 2}); s_tr.on = 0;
    if (i >= 0) {
      int c = obj_find(f, s_tr.row); uint32_t ctl = c == NONE ? 0 : obj_ptr(f, c);
      if (ctl && !mem_r32(o + 28)) { mem_w32(ctl + 10, lst_item(o, i)); ctl_draw(ctl); }
      Event s = {.type = EV_POP_SELECT}; ev_put16(&s, 0, s_tr.row); ev_put32(&s, 2, ctl); ev_put16(&s, 6, mem_r16(o)); ev_put32(&s, 8, o); ev_put16(&s, 12, i); ev_put16(&s, 14, s_tr.prior); os_post(&s);
    } else mem_w16(o + 18, s_tr.prior);
    return true;
  }
  return false;
}

static void handle_event(uint32_t f, uint32_t ev) {
  if (s_tr.on) { if (track(f, false)) paint_run(1); else os_block(0); return; }
  uint16_t type = mem_r16(ev);
  if (type == EV_FRM_CLOSE) { form_delete(f); ret(1); return; }
  if (type == EV_FRM_UPDATE) { form_draw(f); paint_run(1); return; }
  if (type == EV_KEY) {
    uint16_t foc = mem_r16(f + F_FOCUS), chr = mem_r16(ev + 8); if (foc == NONE || obj_type(f, foc) != O_FIELD) { ret(0); return; }
    uint32_t o = obj_ptr(f, foc); int ins = mem_r16(o + 30); if (!(mem_r16(o + 10) & 0x2000)) { ret(0); return; }  // not editable
    char c = chr; win_set(f);
    if (chr == 8) { if (ins) fld_delete(o, ins - 1, ins); } else if ((chr == '\n' && !(mem_r16(o + 10) & 0x0100)) || (chr >= 32 && chr < 256)) fld_insert(o, &c, 1); else { ret(0); return; }
    fld_draw(o); ret(1); return;
  }
  if (type == EV_CTL_ENTER) {
    uint32_t c = mem_r32(ev + 10);
    s_tr.on = TR_CONTROL; s_tr.obj = c; s_tr.r = rect_get(c + 2); s_tr.lit = false; win_set(f); light(true);
    if (track(f, !pen.down)) ret(1); else os_block(0);  // a quick tap may already be over
    return;
  }
  if (type != EV_PEN_DOWN) { ret(0); return; }
  Rect fb = rect_get(f + F_BOUNDS); int x = (int16_t)mem_r16(ev + 4) - fb.x, y = (int16_t)mem_r16(ev + 6) - fb.y;
  for (int i = 0; i < obj_count(f); i++) {
    int t = obj_type(f, i); uint32_t o = obj_ptr(f, i); Rect r = obj_rect(t, o); if (!usable(t, o)) continue;
    if (t == O_CONTROL) continue;
    if (!inside(r, x, y)) continue;
    if (t == O_FIELD) {
      uint16_t old = mem_r16(f + F_FOCUS); mem_w16(f + F_FOCUS, i); win_set(f);
      if (old != NONE && old != i && obj_type(f, old) == O_FIELD) fld_draw(obj_ptr(f, old));
      mem_w16(o + 30, fld_len(o)); fld_draw(o); Event e = {.type = EV_FLD_ENTER}; ev_put16(&e, 0, mem_r16(o)); ev_put32(&e, 2, o); os_post(&e); ret(1); return;
    }
    if (t == O_LIST) { s_tr.on = TR_LIST; s_tr.obj = o; s_tr.r = r; Event e = {.type = EV_PEN_MOVE, .pen_down = true, .x = pen.x, .y = pen.y}; os_post(&e); if (track(f, false)) paint_run(1); else os_block(0); return; }
    if (t == O_TABLE) for (int a = mem_r16(o + T_TOP); a < mem_r16(o + T_ROWS); a++) for (int c = 0; c < mem_r16(o + T_COLS); c++) if (row_on(o, a) && col_on(o, c) && mem_r8(tcell(o, a, c)) != 3 && inside(tbl_cell(o, a, c), x, y)) {
      s_tr.on = TR_TABLE; s_tr.obj = o; s_tr.row = a; s_tr.col = c; s_tr.r = tbl_cell(o, a, c); s_tr.lit = false; win_set(f); light(true); if (track(f, false)) ret(1); else os_block(0); return;
    }
  }
  uint32_t near = nearest_control(f, x, y);
  if (near) { ctl_event(EV_CTL_ENTER, near, false); ret(1); return; }
  ret(0);
}
static void dispatched(uint32_t *ctx, uint32_t r) { if (r & 0xFF) ret(1); else if (form_by_id(ctx[1]) == ctx[0]) handle_event(ctx[0], ctx[2]); else ret(0); }

static void dispatch(uint32_t ev) {
  uint16_t type = mem_r16(ev); uint32_t f = s_active;
  if (type == EV_FRM_OPEN || type == EV_FRM_CLOSE || type == EV_FRM_UPDATE || type == EV_FRM_SAVE || type == EV_FRM_GOTO) f = form_by_id(mem_r16(ev + 8));
  if (!f) { ret(0); return; }
  uint32_t h = mem_r32(f + F_HANDLER);
  if (s_tr.on || !h) { handle_event(f, ev); return; }  // resuming after a wait: the handler has already seen it
  os_call(h, &ev, (uint8_t[]){4}, 1, dispatched, (uint32_t[4]){f, mem_r16(f + F_ID), ev});
}

// FrmDoDialog: run the form until a button is chosen.
static uint32_t s_dlg; static void dialog_run(void);
static void dialog_step(uint32_t *ctx, uint32_t r) {
  if (!(r & 0xFF) && mem_r16(s_scratch + 16) == EV_CTL_SELECT) {
    uint32_t c = mem_r32(s_scratch + 26); int st = mem_r8(c + 16);
    if (st == C_BUTTON) { uint16_t id = mem_r16(c); s_active = ctx[1]; s_dlg = 0; ret(id); return; }
  }
  cpu.pc -= 4;  // go round again
}
static void dialog_run(void) {
  uint32_t f = a32();
  if (s_tr.on) { if (!track(f, false)) { os_block(0); return; } }
  if (s_dlg != f) { mem_w32(s_scratch + 48, s_active); s_dlg = f; s_active = f; form_draw(f); s_paint_n = 0; }
  Event e; uint32_t ev = s_scratch + 16;
  if (!os_next(&e)) { os_block(0); return; }
  if (e.type == EV_APP_STOP) { os_post(&e); s_active = mem_r32(s_scratch + 48); s_dlg = 0; ret(0); return; }
  mem_w16(ev, e.type); mem_w8(ev + 2, e.pen_down); mem_w8(ev + 3, e.taps); mem_w16(ev + 4, e.x); mem_w16(ev + 6, e.y); mem_write(ev + 8, e.data, 16);
  uint32_t ctx[4] = {f, mem_r32(s_scratch + 48)}, h = mem_r32(f + F_HANDLER);
  if (h) { os_call(h, &ev, (uint8_t[]){4}, 1, dialog_step, ctx); return; }
  if (e.type == EV_CTL_SELECT) { dialog_step(ctx, 0); return; }
  handle_event(f, ev); if (!os.waiting) cpu.pc -= 4;
}

bool ui_alert(int *x, int *y) { *x = s_al.box.x + s_al.box.w / 2; *y = s_al.box.y + s_al.box.h / 2; return s_al.on; }
bool ui_wants_text(int *y) {
  if (!os.running || !s_active || s_al.on || s_mn.on || s_hp.on) return false;
  uint16_t i = mem_r16(s_active + F_FOCUS);
  if (i == NONE || i >= obj_count(s_active) || obj_type(s_active, i) != O_FIELD || !(mem_r16(obj_ptr(s_active, i) + 10) & 0x2000)) return false;
  Rect r = rect_get(obj_ptr(s_active, i) + 2);
  if (y) *y = rect_get(s_active + F_BOUNDS).y + r.y + r.h / 2;
  return true;
}

void ui_reset(void) {
  memset(s_forms, 0, sizeof s_forms); s_active = s_menu_id = s_dlg = 0; s_paint_n = 0;
  memset(&s_al, 0, sizeof s_al); memset(&s_hp, 0, sizeof s_hp); memset(&s_mn, 0, sizeof s_mn); memset(&s_tr, 0, sizeof s_tr);
  s_scratch = ptr_new(64); mem_fill(s_scratch, 0, 64); mem_w8(s_scratch + 60, ':');
}

bool ui_trap(uint16_t t) {
  uint32_t p, q; int i, n; Rect r;
  switch (t) {
    // forms
    case 0xA16F: ret(form_load(a16())); break;                                           // FrmInitForm
    case 0xA170: form_delete(a32()); ret(0); break;
    case 0xA171: form_draw(a32()); paint_run(0); break;
    case 0xA172: form_erase(a32()); ret(0); break;
    case 0xA173: ret(s_active); break;                                                   // FrmGetActiveForm
    case 0xA174: s_active = a32(); if (s_active) { s_menu_id = mem_r16(s_active + F_MENU); win_set(s_active); } ret(0); break;
    case 0xA175: ret(s_active ? mem_r16(s_active + F_ID) : 0); break;
    case 0xA178: ret(mem_r16(a32() + F_FOCUS)); break;
    case 0xA179: p = a32(); n = a16(); i = mem_r16(p + F_FOCUS); mem_w16(p + F_FOCUS, n);  // FrmSetFocus
      if (visible(p)) { win_set(p); if (i != NONE && obj_type(p, i) == O_FIELD) fld_draw(obj_ptr(p, i)); if (n != NONE && obj_type(p, n) == O_FIELD) fld_draw(obj_ptr(p, n)); } ret(0); break;
    case 0xA17A: p = a32(); handle_event(p, a32()); break;                               // FrmHandleEvent
    case 0xA17B: p = a32(); rect_put(a32(), rect_get(p + F_BOUNDS)); ret(0); break;
    case 0xA17C: ret(a32()); break;                                                      // FrmGetWindowHandle
    case 0xA17D: ret(mem_r16(a32() + F_ID)); break;
    case 0xA17E: ret(form_by_id(a16())); break;
    case 0xA17F: ret(obj_count(a32())); break;
    case 0xA180: p = a32(); ret(obj_find(p, a16())); break;                              // FrmGetObjectIndex
    case 0xA181: p = a32(); ret(obj_id(p, a16())); break;
    case 0xA182: p = a32(); ret(obj_type(p, a16())); break;
    case 0xA183: p = a32(); ret(obj_ptr(p, a16())); break;                               // FrmGetObjectPtr
    case 0xA184: case 0xA185: {                                                          // FrmHideObject, FrmShowObject
      p = a32(); i = a16(); int ty = obj_type(p, i); q = attr_at(ty, obj_ptr(p, i)); r = obj_rect(ty, obj_ptr(p, i));
      if (q) mem_w16(q, t == 0xA185 ? mem_r16(q) | usable_bit(ty) : mem_r16(q) & ~usable_bit(ty));
      if (visible(p)) { win_set(p); if (t == 0xA185) obj_draw(p, i); else { if (ty == O_LABEL) { win.font = mem_r8(obj_ptr(p, i) + 8); r.w = text_w(mem_r32(obj_ptr(p, i) + 10)); r.h = font_height(win.font); } gfx_fill(&win, (Rect){r.x - 1, r.y - 1, r.w + 2, r.h + 2}, OP_SET, 0, 0); } }
      paint_run(0); break; }
    case 0xA186: p = a32(); i = a16(); r = obj_rect(obj_type(p, i), obj_ptr(p, i)); q = a32(); mem_w16(q, r.x); mem_w16(a32(), r.y); ret(0); break;
    case 0xA199: p = a32(); i = a16(); rect_put(a32(), obj_rect(obj_type(p, i), obj_ptr(p, i))); ret(0); break;
    case 0xA188: p = a32(); ret(!!(mem_r16(obj_ptr(p, a16()) + 14) & 0x2000)); break;    // FrmGetControlValue
    case 0xA189: p = a32(); q = obj_ptr(p, a16()); ctl_set(q, a16()); if (visible(p)) { win_set(p); ctl_draw(q); } ret(0); break;
    case 0xA18A: p = a32(); n = a8(); q = NONE; for (i = 0; i < obj_count(p); i++) if (obj_type(p, i) == O_CONTROL && mem_r8(obj_ptr(p, i) + 18) == n && (mem_r16(obj_ptr(p, i) + 14) & 0x2000)) q = i; ret(q); break;
    case 0xA18B: p = a32(); n = a8(); i = obj_find(p, a16()); if (i != NONE) { q = obj_ptr(p, i); ctl_set(q, true); win_set(p); group_select(p, q); if (visible(p)) ctl_draw(q); } ret(0); break;
    case 0xA18C: p = a32(); i = obj_find(p, a16()); q = a32(); if (i != NONE) { uint32_t d = mem_r32(obj_ptr(p, i) + 10); mem_copy(d, q, mem_strlen(q) + 1); if (visible(p)) { win_set(p); obj_draw(p, i); } } ret(0); break;  // FrmCopyLabel
    case 0xA18E: p = a32(); i = obj_find(p, a16()); ret(i == NONE ? 0 : mem_r32(obj_ptr(p, i) + 10)); break;
    case 0xA190: case 0xA191: case 0xA19A: p = a32(); q = t == 0xA190 ? 0 : a32(); ret(0); // title get, set, copy
      for (i = 0; i < obj_count(p); i++) if (obj_type(p, i) == O_TITLE) { uint32_t o = obj_ptr(p, i); if (t == 0xA191) mem_w32(o + 8, q); else if (t == 0xA19A) mem_copy(mem_r32(o + 8), q, mem_strlen(q) + 1); if (q && visible(p)) { win_set(p); gfx_fill(&win, (Rect){0, 0, rect_get(p + F_BOUNDS).w, 13}, OP_SET, 0, 0); obj_draw(p, i); } ret(mem_r32(o + 8)); }
      break;
    case 0xA192: alert_run(); break;                                                     // FrmAlert
    case 0xA194: if (!s_al.on) { uint32_t sp = cpu.a[7]; for (i = 0; i < 3; i++) s_al.sub[i] = mem_r32(sp + 2 + i * 4); } alert_run(); break;  // FrmCustomAlert
    case 0xA195: help_run(); break;                                                      // FrmHelp
    case 0xA193: dialog_run(); break;                                                    // FrmDoDialog
    case 0xA198: ret(visible(a32())); break;
    case 0xA19B: n = a16(); if (s_active) { form_event(EV_FRM_SAVE, mem_r16(s_active + F_ID)); form_event(EV_FRM_CLOSE, mem_r16(s_active + F_ID)); } form_event(EV_FRM_LOAD, n); form_event(EV_FRM_OPEN, n); ret(0); break;  // FrmGotoForm
    case 0xA19C: n = a16(); form_event(EV_FRM_LOAD, n); form_event(EV_FRM_OPEN, n); ret(0); break;  // FrmPopupForm
    case 0xA19D: { Event e = {.type = EV_FRM_UPDATE}; ev_put16(&e, 0, a16()); ev_put16(&e, 2, a16()); os_post(&e); ret(0); break; }
    case 0xA19E: n = a16(); if (s_active) form_delete(s_active); s_active = form_by_id(n); if (s_active) { s_menu_id = mem_r16(s_active + F_MENU); win_set(s_active); } ret(0); break;  // FrmReturnToForm
    case 0xA19F: p = a32(); mem_w32(p + F_HANDLER, a32()); ret(0); break;                // FrmSetEventHandler
    case 0xA1A0: dispatch(a32()); break;                                                 // FrmDispatchEvent
    case 0xA1A1: for (i = 0; i < MAX_FORMS; i++) if (s_forms[i]) form_delete(s_forms[i]); s_active = 0; ret(0); break;  // FrmCloseAllForms (no frmClose callbacks)
    case 0xA1A2: ret(0); break;
    case 0xA1A3: p = a32(); ret(mem_r32(obj_ptr(p, a16()) + 12)); break;                 // gadget data
    case 0xA1A4: p = a32(); q = obj_ptr(p, a16()); mem_w32(q + 12, a32()); ret(0); break;
    // controls
    case 0xA10D: ctl_draw(a32()); ret(0); break;
    case 0xA10F: case 0xA110: p = a32(); mem_w16(p + 14, t == 0xA110 ? mem_r16(p + 14) | 0x8000 : mem_r16(p + 14) & 0x7FFF); if (t == 0xA110) ctl_draw(p); else { r = rect_get(p + 2); gfx_fill(&win, (Rect){r.x - 1, r.y - 1, r.w + 2, r.h + 2}, OP_SET, 0, 0); } ret(0); break;
    case 0xA111: ret(!!(mem_r16(a32() + 14) & 0x2000)); break;                           // CtlGetValue
    case 0xA112: p = a32(); ctl_set(p, a16()); if (s_active && visible(s_active)) ctl_draw(p); ret(0); break;
    case 0xA113: ret(mem_r32(a32() + 10)); break;
    case 0xA114: p = a32(); mem_w32(p + 10, a32()); if (s_active && visible(s_active)) ctl_draw(p); ret(0); break;
    case 0xA116: ctl_event(EV_CTL_SELECT, a32(), true); ret(0); break;
    case 0xA117: case 0xA118: a32(); a8(); ret(0); break;
    // fields
    case 0xA135: fld_draw(a32()); ret(0); break;
    case 0xA139: ret(fld_text(a32())); break;                                            // FldGetTextPtr
    case 0xA13F: case 0xA158: p = a32(); q = a32(); mem_w32(p + 16, q); mem_w32(p + 12, q ? handle_ptr(q) : 0); fld_set_len(p); ret(0); break;  // FldSetText, FldSetTextHandle
    case 0xA159: p = a32(); mem_w32(p + 12, a32()); mem_w32(p + 16, 0); fld_set_len(p); ret(0); break;
    case 0xA14B: ret(fld_len(a32())); break;
    case 0xA153: ret(mem_r32(a32() + 16)); break;
    case 0xA154: ret(0); break;
    case 0xA155: ret(!!(mem_r16(a32() + 10) & 0x0400)); break;                           // FldDirty
    case 0xA160: p = a32(); n = a8(); mem_w16(p + 10, n ? mem_r16(p + 10) | 0x0400 : mem_r16(p + 10) & ~0x0400); ret(0); break;
    case 0xA143: case 0xA144: ret(0); break;
    case 0xA145: ret(mem_r16(a32() + 30)); break;
    case 0xA146: case 0xA302: p = a32(); mem_w16(p + 30, a16()); ret(0); break;
    case 0xA15A: ret(mem_r16(a32() + 28)); break;
    case 0xA15B: p = a32(); mem_w16(p + 28, a16()); ret(0); break;
    case 0xA15D: { char b[128]; p = a32(); q = a32(); n = a16(); if (n > 127) n = 127; mem_read(q, b, n); i = fld_insert(p, b, n); fld_draw(p); ret(i); break; }  // FldInsert
    case 0xA15E: p = a32(); i = a16(); fld_delete(p, i, a16()); fld_draw(p); ret(0); break;
    // lists
    case 0xA1B0: p = a32(); mem_w32(p + 28, a32()); ret(0); break;                       // LstSetDrawFunction
    case 0xA1B1: p = a32(); lst_draw(p, rect_get(p + 2), true); if (mem_r32(p + 28)) paint_later(p, false); paint_run(0); break;
    case 0xA1B3: ret((int16_t)mem_r16(a32() + 18)); break;
    case 0xA1B4: p = a32(); ret(lst_item(p, a16())); break;
    case 0xA1B6: p = a32(); mem_w16(p + 8, a16() * font_height(mem_r8(p + 22))); ret(0); break;
    case 0xA1B7: p = a32(); mem_w16(p + 18, a16()); ret(0); break;                       // LstSetSelection
    case 0xA1B8: p = a32(); mem_w32(p + 12, a32()); n = a16(); mem_w16(p + 16, n); mem_w16(p + 20, 0); mem_w16(p + 18, n ? 0 : NONE); ret(0); break;
    case 0xA1B9: p = a32(); n = (int16_t)a16(); i = (int16_t)mem_r16(p + 20); if (n < i) i = n; if (n >= i + lst_rows(p)) i = n - lst_rows(p) + 1; mem_w16(p + 20, i); ret(0); break;
    case 0xA1BA: ret(mem_r16(a32() + 16)); break;
    case 0xA2B5: p = a32(); mem_w16(p + 20, a16()); ret(0); break;
    // menus
    case 0xA1BD: s_menu_id = a16(); ret(s_menu_id); break;                               // MenuInit: the id serves as the handle
    case 0xA1BE: ret(0); break;
    case 0xA1BF: menu_run(); break;
    case 0xA1C1: ret(0); break;
    case 0xA1C2: ret(s_menu_id); break;
    case 0xA1C3: q = s_menu_id; s_menu_id = a32(); ret(q); break;
    case 0xA2F0: p = a32(); mem_w16(p + F_MENU, a16()); if (p == s_active) s_menu_id = mem_r16(p + F_MENU); ret(0); break;
    // tables
    case 0xA1CA: tbl_draw(a32(), true); paint_run(0); break;
    case 0xA1E5: tbl_draw(a32(), false); paint_run(0); break;                            // TblRedrawTable
    case 0xA1CB: gfx_fill(&win, rect_get(a32() + 2), OP_SET, 0, 0); ret(0); break;
    case 0xA1CD: p = a32(); i = a16(); n = a16(); rect_put(a32(), tbl_cell(p, i, n)); ret(0); break;
    case 0xA1CF: p = a32(); i = a16(); ret((int16_t)mem_r16(tcell(p, i, a16()) + 2)); break;
    case 0xA1D0: p = a32(); i = a16(); n = a16(); mem_w16(tcell(p, i, n) + 2, a16()); ret(0); break;
    case 0xA1D1: p = a32(); i = a16(); n = a16(); mem_w8(tcell(p, i, n), a8()); ret(0); break;
    case 0xA1EE: p = a32(); i = a16(); n = a16(); mem_w32(tcell(p, i, n) + 4, a32()); ret(0); break;
    case 0xA1D2: case 0xA1E7: ret(0); break;
    case 0xA1D3: p = a32(); q = trow(p, a16()) + 8; mem_w16(q, a8() ? mem_r16(q) | ROW_USABLE : mem_r16(q) & ~ROW_USABLE); ret(0); break;
    case 0xA1D4: ret(mem_r16(a32() + T_ROWS)); break;
    case 0xA1D5: p = a32(); q = tcol(p, a16()); mem_w32(q + 6, a32()); ret(0); break;    // TblSetCustomDrawProcedure
    case 0xA1DB: p = a32(); q = trow(p, a16()); mem_w16(q + 2, a16()); ret(0); break;
    case 0xA1DC: p = a32(); ret(mem_r16(tcol(p, a16()))); break;
    case 0xA1DD: p = a32(); ret(mem_r16(trow(p, a16()))); break;
    case 0xA1DE: p = a32(); q = trow(p, a16()); mem_w16(q, a16()); ret(0); break;
    case 0xA1DF: p = a32(); q = trow(p, a16()) + 8; mem_w16(q, mem_r16(q) | ROW_INVALID); ret(0); break;
    case 0xA1E0: p = a32(); for (i = 0; i < mem_r16(p + T_ROWS); i++) mem_w16(trow(p, i) + 8, mem_r16(trow(p, i) + 8) | ROW_INVALID); ret(0); break;
    case 0xA1E1: p = a32(); q = a32(); i = mem_r16(p + T_CUR); mem_w16(q, i); mem_w16(a32(), mem_r16(p + T_CUR + 2)); ret(i != NONE); break;
    case 0xA1EA: p = a32(); q = tcol(p, a16()) + 2; mem_w16(q, a8() ? 0x8000 : 0); ret(0); break;
    case 0xA1EB: p = a32(); ret(mem_r16(trow(p, a16()) + 2)); break;
    case 0xA1EC: p = a32(); q = tcol(p, a16()); mem_w16(q, a16()); ret(0); break;
    case 0xA1F3: p = a32(); ret(mem_r32(trow(p, a16()) + 4)); break;
    case 0xA1F4: p = a32(); q = trow(p, a16()); mem_w32(q + 4, a32()); ret(0); break;
    default: return false;
  }
  return true;
}
