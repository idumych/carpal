#include "os.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

OsState os;
static uint32_t s_ap;
#define EPOCH_1904 2082844800u
#define RETURN_STUB (RAM_BASE + 4)
#define EXIT_STUB (RAM_BASE + 8)

uint8_t a8(void) { uint8_t v = mem_r8(s_ap); s_ap += 2; return v; }  // bytes sit in the high half of a word
uint16_t a16(void) { uint16_t v = mem_r16(s_ap); s_ap += 2; return v; }
uint32_t a32(void) { uint32_t v = mem_r32(s_ap); s_ap += 4; return v; }
void ret(uint32_t v) { cpu.d[0] = cpu.a[0] = v; }

void cpu_fault(const char *why, uint32_t info) {
  cpu.stop = 1;
  if (!os.fault) { os.fault = why; os.fault_info = info; os.fault_pc = cpu.pc; }
  os.running = false;
}

Rect rect_get(uint32_t p) { return (Rect){mem_r16(p), mem_r16(p + 2), mem_r16(p + 4), mem_r16(p + 6)}; }
void rect_put(uint32_t p, Rect r) { mem_w16(p, r.x); mem_w16(p + 2, r.y); mem_w16(p + 4, r.w); mem_w16(p + 6, r.h); }

// ---- calling guest code ----
typedef struct { Cont cont; uint32_t ctx[4], sp, pc; } Frame;
static Frame s_frames[12];
static int s_depth;

void os_call(uint32_t fn, const uint32_t *args, const uint8_t *sizes, int n, Cont cont, const uint32_t ctx[4]) {
  if (s_depth == 12) { cpu_fault("callbacks too deep", fn); return; }
  Frame *f = &s_frames[s_depth++];
  f->cont = cont; f->sp = cpu.a[7]; f->pc = cpu.pc;
  if (ctx) memcpy(f->ctx, ctx, sizeof f->ctx);
  while (n--) {
    if (sizes[n] == 4) { cpu.a[7] -= 4; mem_w32(cpu.a[7], args[n]); }
    else { cpu.a[7] -= 2; mem_w16(cpu.a[7], sizes[n] == 1 ? args[n] << 8 : args[n]); }
  }
  cpu.a[7] -= 4; mem_w32(cpu.a[7], RETURN_STUB);
  cpu.pc = fn;
}
static void call_returned(void) {
  if (!s_depth) { cpu_fault("stray callback return", 0); return; }
  Frame f = s_frames[--s_depth];
  cpu.a[7] = f.sp; cpu.pc = f.pc;
  if (f.cont) f.cont(f.ctx, cpu.d[0]);
}

// ---- events ----
static Event s_q[24];
static uint8_t s_qh, s_qn;
__typeof__(pen) pen;

void os_post(const Event *e) {
  if (s_qn && e->type == EV_PEN_MOVE) {  // keep only the newest drag position
    Event *last = &s_q[(s_qh + s_qn - 1) % 24];
    if (last->type == EV_PEN_MOVE) { *last = *e; os.waiting = false; return; }
  }
  if (s_qn < 24) s_q[(s_qh + s_qn++) % 24] = *e;
  os.waiting = false;
}
void ev_put16(Event *e, int o, uint16_t v) { e->data[o] = v >> 8; e->data[o + 1] = v; }
void ev_put32(Event *e, int o, uint32_t v) { ev_put16(e, o, v >> 16); ev_put16(e, o + 2, v); }
void os_pen(bool down, int x, int y) {
  uint8_t type = down ? pen.down ? EV_PEN_MOVE : EV_PEN_DOWN : EV_PEN_UP;
  if (!down && !pen.down) return;
  pen.down = down; pen.x = x; pen.y = y;
  Event e = {.type = type, .pen_down = down, .taps = 1, .x = x, .y = y};
  if (type == EV_PEN_UP) for (int i = 0; i < 2; i++) { ev_put16(&e, i * 4, x); ev_put16(&e, i * 4 + 2, y); }
  os_post(&e);
}
void os_key(uint16_t chr) {
  Event e = {.type = EV_KEY, .pen_down = pen.down, .x = pen.x, .y = pen.y};
  ev_put16(&e, 0, chr);
  os_post(&e);
}
void os_stop_app(void) { Event e = {.type = EV_APP_STOP}; os_post(&e); }

void os_block(uint32_t ms) {
  cpu.pc -= 4;  // run the same call again on wake-up
  cpu.stop = 1; os.waiting = true;
  os.wake_ms = ms ? plat_ms() + ms : 0;
}

bool os_next(Event *e) {
  if (!s_qn) return false;
  *e = s_q[s_qh]; s_qh = (s_qh + 1) % 24; s_qn--;
  return true;
}
static uint32_t s_wait_from; static bool s_in_wait;
static void evt_get(uint32_t out, int32_t ticks) {
  Event e = {.type = EV_NIL, .pen_down = pen.down, .x = pen.x, .y = pen.y};
  if (!os_next(&e)) {
    if (!s_in_wait) { s_in_wait = true; s_wait_from = plat_ms(); }
    uint32_t total = ticks * 10u, gone = plat_ms() - s_wait_from;
    if (ticks < 0) { os_block(0); return; }
    if (gone < total) { os_block(total - gone); return; }
  }
  s_in_wait = false;
  mem_w16(out, e.type); mem_w8(out + 2, e.pen_down); mem_w8(out + 3, e.taps);
  mem_w16(out + 4, e.x); mem_w16(out + 6, e.y); mem_write(out + 8, e.data, 16);
}

// ---- launching ----
static uint32_t s_seed, s_app_info;
static struct { uint32_t creator, value; uint16_t num; } s_ftr[12];

bool os_launch(uint32_t size) {
  memset(&os, 0, sizeof os); memset(&cpu, 0, sizeof cpu); memset(s_ftr, 0, sizeof s_ftr);
  s_depth = s_qn = s_qh = 0; s_in_wait = false; pen.down = false;
  mem_reset(size);
  mem_w32(RETURN_STUB, 0x4E4FAFFF); mem_w32(EXIT_STUB, 0x4E4FAFFE);
  win_reset(); ui_reset(); dm_reset();
  s_seed = plat_unix_local();
  uint32_t code = prc_find(FOURCC('c', 'o', 'd', 'e'), 1, NULL);
  if (!code) return false;
  s_app_info = ptr_new(48);
  mem_fill(s_app_info, 0, 48);
  mem_w32(s_app_info + 12, handle_wrap(code));  // start-up code relocates against this
  mem_w16(s_app_info + 6, 0x0F);  // new thread, stack, globals; UI app
  cpu.a[7] = RAM_BASE + RAM_SIZE - 16;
  cpu.a[7] -= 4; mem_w32(cpu.a[7], EXIT_STUB);
  cpu.pc = code;
  return os.running = true;
}
void os_run(int budget) {
  if (!os.running) return;
  if (os.waiting) {
    if (!os.wake_ms || (int32_t)(plat_ms() - os.wake_ms) < 0) return;
    os.waiting = false;
  }
  m68k_run(budget);
}

// Compressed initial globals ("data" 0). The app's own start-up code applies the relocations that follow.
static void load_globals(uint32_t a5) {
  uint32_t size, p = prc_find(FOURCC('d', 'a', 't', 'a'), 0, &size), end = p + size;
  if (!p) return;
  p += 4;
  for (int part = 0; part < 3 && !cpu.stop; part++) {
    uint32_t d = a5 + mem_r32(p); p += 4;
    for (uint8_t b; (b = mem_r8(p++)) && p < end && !cpu.stop;) {
      int n;
      if (b & 0x80) for (n = (b & 0x7F) + 1; n--;) mem_w8(d++, mem_r8(p++));
      else if (b & 0x40) { n = (b & 0x3F) + 1; mem_fill(d, 0, n); d += n; }
      else if (b & 0x20) { n = (b & 0x1F) + 2; mem_fill(d, mem_r8(p++), n); d += n; }
      else if (b & 0x10) { n = (b & 0x0F) + 1; mem_fill(d, 0xFF, n); d += n; }
      else {
        uint8_t o[8] = {0};
        if (b == 1) { o[4] = o[5] = 0xFF; o[6] = mem_r8(p++); o[7] = mem_r8(p++); }
        else if (b == 2) { o[4] = 0xFF; for (n = 5; n < 8; n++) o[n] = mem_r8(p++); }
        else if (b == 3) { o[0] = 0xA9; o[1] = 0xF0; o[4] = mem_r8(p++); o[5] = mem_r8(p++); o[7] = mem_r8(p++); }
        else if (b == 4) { o[0] = 0xA9; o[1] = 0xF0; for (n = 3; n < 6; n++) o[n] = mem_r8(p++); o[7] = mem_r8(p++); }
        else { cpu_fault("bad data resource", b); return; }
        mem_write(d, o, 8); d += 8;
      }
    }
  }
}
static void app_startup(void) {
  uint32_t info = a32(), prev = a32(), glob = a32(), size, p = 0;
  uint32_t c0 = prc_find(FOURCC('c', 'o', 'd', 'e'), 0, &size);
  if (c0 && size >= 8) {
    uint32_t above = mem_r32(c0), below = mem_r32(c0 + 4);
    p = ptr_new(above + below);
    if (!p) { cpu_fault("app needs too much memory", above + below); return; }
    mem_fill(p, 0, above + below);
    cpu.a[5] = p + below;
    load_globals(cpu.a[5]);
  }
  mem_w32(info, s_app_info); mem_w32(prev, 0); mem_w32(glob, p);
  ret(0);
}

// ---- strings ----
static int str_cmp(uint32_t a, uint32_t b, uint32_t n, bool fold) {
  while (n--) {
    uint8_t x = mem_r8(a++), y = mem_r8(b++);
    if (fold) { if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; }
    if (x != y) return x < y ? -1 : 1;
    if (!x || cpu.stop) break;
  }
  return 0;
}
static uint32_t str_put(uint32_t d, const char *s) { mem_write(d, s, strlen(s) + 1); return d; }

static int str_format(uint32_t out, uint32_t fmt, uint32_t args) {
  uint32_t o = out; uint8_t c;
  while ((c = mem_r8(fmt++)) && !cpu.stop) {
    if (c != '%') { mem_w8(o++, c); continue; }
    bool left = false, zero = false, lng = false, plus = false; int width = 0;
    for (;; fmt++) {
      c = mem_r8(fmt);
      if (c == '-') left = true; else if (c == '+') plus = true; else if (c == '0') zero = true;
      else if (c != ' ') break;
    }
    for (; c >= '0' && c <= '9'; c = mem_r8(++fmt)) width = width * 10 + c - '0';
    while (c == 'l' || c == 'h') { lng |= c == 'l'; c = mem_r8(++fmt); }
    fmt++;
    char buf[16]; uint32_t len, src = 0;
    if (c == 's') { src = mem_r32(args); args += 4; len = mem_strlen(src); }
    else if (c == 'c') { buf[0] = mem_r16(args); args += 2; len = 1; }
    else if (c == '%' || !strchr("duixX", c) || !c) { mem_w8(o++, c); if (!c) return o - out - 1; continue; }
    else {
      uint32_t v = lng ? mem_r32(args) : mem_r16(args); args += lng ? 4 : 2;
      bool hex = c == 'x' || c == 'X', neg = false;
      if (hex) { zero = true; if (!width) width = lng ? 8 : 4; }  // Palm pads hex to its full size
      if (c == 'd' || c == 'i') { if (!lng) v = (int16_t)v; neg = (int32_t)v < 0; if (neg) v = -v; }
      len = 0;
      do { buf[15 - len++] = "0123456789ABCDEF"[v % (hex ? 16 : 10)]; v /= hex ? 16 : 10; } while (v);
      while (zero && (int)len + neg < width && len < 14) buf[15 - len++] = '0';
      if (neg || plus) buf[15 - len++] = neg ? '-' : '+';
      memmove(buf, buf + 16 - len, len);
    }
    if (width > 64) width = 64;
    if (!left) for (int i = len; i < width; i++) mem_w8(o++, ' ');
    if (src) { mem_copy(o, src, len); o += len; } else for (uint32_t i = 0; i < len; i++) mem_w8(o++, buf[i]);
    if (left) for (int i = len; i < width; i++) mem_w8(o++, ' ');
  }
  mem_w8(o, 0);
  return o - out;
}

// ---- dates: days since 1904-01-01; packed DateType is year-1904:7 month:4 day:5 ----
static const uint8_t MDAYS[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
static int mdays(int y, int m) { return MDAYS[m - 1] + (m == 2 && !(y % 4) && (y % 100 || !(y % 400))); }
static uint16_t days_to_date(uint32_t days) {
  int y = 1904, m = 1;
  for (uint32_t n; days >= (n = mdays(y, 2) == 29 ? 366 : 365); y++) days -= n;
  while (days >= (uint32_t)mdays(y, m)) days -= mdays(y, m++);
  return (y - 1904) << 9 | m << 5 | (days + 1);
}
static uint32_t date_to_days(uint16_t d) {
  int y = 1904 + (d >> 9), m = d >> 5 & 15; uint32_t days = (d & 31) - 1;
  for (int i = 1904; i < y; i++) days += mdays(i, 2) == 29 ? 366 : 365;
  for (int i = 1; i < m && i <= 12; i++) days += mdays(y, i);
  return days;
}
static void put_datetime(uint32_t secs, uint32_t p) {
  uint32_t days = secs / 86400, t = secs % 86400; uint16_t d = days_to_date(days);
  uint16_t f[7] = {t % 60, t / 60 % 60, t / 3600, d & 31, d >> 5 & 15, 1904 + (d >> 9), (days + 5) % 7};
  for (int i = 0; i < 7; i++) mem_w16(p + i * 2, f[i]);  // 1904-01-01 was a Friday
}
static uint32_t now(void) { return plat_unix_local() + EPOCH_1904; }

// FlpEmDispatch: the operation is in D2. Doubles come back through a pointer passed first.
// Only operations confirmed against real compiled code are here.
static double arg_f64(void) { uint64_t b = (uint64_t)a32() << 32; b |= a32(); double v; memcpy(&v, &b, 8); return v; }
static float arg_f32(void) { uint32_t b = a32(); float v; memcpy(&v, &b, 4); return v; }
static void ret_f32(float v) { uint32_t b; memcpy(&b, &v, 4); cpu.d[0] = b; }
static void put_f64(uint32_t p, double v) { uint64_t b; memcpy(&b, &v, 8); mem_w32(p, b >> 32); mem_w32(p + 4, b); cpu.a[0] = p; }
static void float_op(uint8_t op) {
  uint32_t p; double a, b;
  switch (op) {
    case 0x04: ret_f32((int32_t)a32()); break;                       // long to float
    case 0x08: p = a32(); put_f64(p, (int32_t)a32()); break;         // long to double
    case 0x0B: p = a32(); put_f64(p, arg_f32()); break;              // float to double
    case 0x16: a = arg_f64(); cpu.d[0] = a >= 2147483647.0 ? 0x7FFFFFFF : a > -2147483648.0 ? (uint32_t)(int32_t)a : 0x80000000u; break;
    case 0x30: { float x = arg_f32(); ret_f32(x - arg_f32()); break; }
    case 0x33: p = a32(); a = arg_f64(); b = arg_f64(); put_f64(p, a + b); break;
    case 0x34: p = a32(); a = arg_f64(); b = arg_f64(); put_f64(p, a * b); break;
    case 0x36: p = a32(); a = arg_f64(); b = arg_f64(); put_f64(p, a / b); break;
    default: cpu_fault("unsupported float op", op);
  }
}

static bool misc_trap(uint16_t t) {
  uint32_t p, q, n, v;
  switch (t) {
    // memory
    case 0xA011: a16(); n = a32(); ret(ptr_new(n)); break;                              // MemChunkNew
    case 0xA012: ptr_free(a32()); ret(0); break;                                         // MemPtrFree
    case 0xA013: ret(ptr_new(a32())); break;                                             // MemPtrNew
    case 0xA014: ret(handle_of(a32())); break;                                           // MemPtrRecoverHandle
    case 0xA016: ret(ptr_size(a32())); break;                                            // MemPtrSize
    case 0xA01C: p = a32(); ret(ptr_resize(p, a32()) ? 0 : 0x0102); break;               // MemPtrResize
    case 0xA01E: ret(handle_new(a32())); break;                                          // MemHandleNew
    case 0xA021: p = a32(); handle_lock(p, 1); ret(handle_ptr(p)); break;                // MemHandleLock
    case 0xA022: handle_lock(a32(), -1); ret(0); break;                                  // MemHandleUnlock
    case 0xA035: p = handle_of(a32()); if (p) handle_lock(p, -1); ret(0); break;         // MemPtrUnlock
    case 0xA02B: handle_free(a32()); ret(0); break;                                      // MemHandleFree
    case 0xA02D: ret(ptr_size(handle_ptr(a32()))); break;                                // MemHandleSize
    case 0xA033: p = a32(); ret(handle_resize(p, a32()) ? 0 : 0x0102); break;            // MemHandleResize
    case 0xA01B: case 0xA032: case 0xA00E: ret(0); break;                                // set owner, compact
    case 0xA026: p = a32(); q = a32(); mem_copy(p, q, a32()); ret(0); break;             // MemMove
    case 0xA027: p = a32(); n = a32(); mem_fill(p, a8(), n); ret(0); break;              // MemSet
    case 0xA00B: a16(); p = a32(); q = a32(); v = heap_free_bytes(&n); mem_w32(p, v); mem_w32(q, n); ret(0); break;
    case 0xA2D7: {                                                                       // MemCmp
      p = a32(); q = a32(); n = a32(); int r = 0;
      while (n-- && !r && !cpu.stop) r = mem_r8(p++) - mem_r8(q++);
      ret(r < 0 ? -1 : r > 0); break;
    }
    // resources
    case 0xA05F: case 0xA060: p = a32(); ret(handle_wrap(prc_find(p, a16(), NULL))); break;  // DmGetResource
    case 0xA061: mem_w32(a32(), 0); ret(0); break;                                       // DmReleaseResource
    // system
    case 0xA08F: app_startup(); break;                                                   // SysAppStartup
    case 0xA090: ret(0); break;                                                          // SysAppExit
    case 0xA0A9: ret(0); break;                                                          // SysHandleEvent
    case 0xA0A0: {                                                                       // SysTaskDelay
      n = a32() * 10;
      if (!s_in_wait) { s_in_wait = true; s_wait_from = plat_ms(); }
      v = plat_ms() - s_wait_from;
      if (v < n) os_block(n - v); else { s_in_wait = false; ret(0); }
      break;
    }
    case 0xA0A7: ret(0x0502); break;                                                     // SysUIAppSwitch: nothing to switch to
    case 0xA306: float_op(cpu.d[2]); break;                                              // FlpEmDispatch
    case 0xA281: ret(0); break;                                                          // GrfSetState
    case 0xA0BC: p = a32(); q = prc_find(FOURCC('t', 'S', 'T', 'R'), a16(), NULL); if (q) mem_copy(p, q, mem_strlen(q) + 1); ret(0); break;
    case 0xA2F5: {                                                                       // SysStringByIndex
      q = prc_find(FOURCC('t', 'S', 'T', 'L'), a16(), NULL); int i = a16(); p = a32(); int cap = a16(), o = 0; uint8_t c;
      if (q && cap > 0) {
        for (; (c = mem_r8(q)) && !cpu.stop; q++) if (o < cap - 1) mem_w8(p + o++, c);   // shared prefix
        n = mem_r16(q + 1); q += 3;
        if ((uint32_t)i < n) { while (i--) q += mem_strlen(q) + 1; while (o < cap - 1 && (c = mem_r8(q++)) && !cpu.stop) mem_w8(p + o++, c); } else o = 0;
      }
      if (cap > 0) mem_w8(p + o, 0);
      ret(p); break;
    }
    case 0xA0C2: v = a32(); if (v) s_seed = v; s_seed = s_seed * 1103515245 + 12345; ret(s_seed >> 16 & 0x7FFF); break;
    case 0xA2E9: ret(100); break;                                                        // SysTicksPerSecond
    case 0xA084: cpu_fault("app error", mem_r32(s_ap + 6)); break;                       // ErrDisplayFileLineMsg
    // strings
    case 0xA0C5: p = a32(); q = a32(); mem_copy(p, q, mem_strlen(q) + 1); ret(p); break; // StrCopy
    case 0xA0C6: p = a32(); q = a32(); mem_copy(p + mem_strlen(p), q, mem_strlen(q) + 1); ret(p); break;
    case 0xA0C7: ret(mem_strlen(a32())); break;                                          // StrLen
    case 0xA0C8: p = a32(); ret(str_cmp(p, a32(), ~0u, false)); break;                   // StrCompare
    case 0xA0CA: p = a32(); ret(str_cmp(p, a32(), ~0u, true)); break;                    // StrCaselessCompare
    case 0xA2ED: p = a32(); q = a32(); ret(str_cmp(p, q, a32(), false)); break;          // StrNCompare
    case 0xA2EE: p = a32(); q = a32(); ret(str_cmp(p, q, a32(), true)); break;
    case 0xA0C9: { char b[16]; p = a32(); snprintf(b, sizeof b, "%ld", (long)(int32_t)a32()); ret(str_put(p, b)); break; }
    case 0xA0CB: { char b[16]; p = a32(); snprintf(b, sizeof b, "%08lX", (unsigned long)a32()); ret(str_put(p, b)); break; }
    case 0xA0CC: p = a32(); v = a16(); while ((q = mem_r8(p)) && q != v && !cpu.stop) p++; ret(q == v ? p : 0); break;
    case 0xA0CD: p = a32(); q = a32(); n = mem_strlen(q);                                // StrStr
      while (mem_r8(p) && !cpu.stop && str_cmp(p, q, n, false)) p++;
      ret(mem_r8(p) || !n ? p : 0); break;
    case 0xA0CE: { char b[16]; mem_gets(a32(), b, sizeof b); ret(atoi(b)); break; }      // StrAToI
    case 0xA0CF: p = a32(); q = a32(); do { v = mem_r8(q++); mem_w8(p++, v >= 'A' && v <= 'Z' ? v + 32 : v); } while (v && !cpu.stop); ret(0); break;
    case 0xA2CE: p = a32(); q = a32(); n = (int16_t)a16(); v = p;                        // StrNCopy
      for (uint8_t c = 1; (int32_t)n > 0 && !cpu.stop; n--) { if (c) c = mem_r8(q++); mem_w8(p++, c); } ret(v); break;
    case 0xA2DE: p = a32(); q = a32(); ret(str_format(p, q, s_ap)); break;               // StrPrintF
    case 0xA2DF: p = a32(); q = a32(); ret(str_format(p, q, a32())); break;              // StrVPrintF
    // time
    case 0xA0F5: ret(now()); break;                                                      // TimGetSeconds
    case 0xA0F7: ret(plat_ms() / 10); break;                                             // TimGetTicks
    case 0xA0FC: v = a32(); put_datetime(v, a32()); ret(0); break;                       // TimSecondsToDateTime
    case 0xA0FD: p = a32();                                                              // TimDateTimeToSeconds
      v = date_to_days((mem_r16(p + 10) - 1904) << 9 | mem_r16(p + 8) << 5 | mem_r16(p + 6));
      ret(v * 86400 + mem_r16(p + 4) * 3600 + mem_r16(p + 2) * 60 + mem_r16(p)); break;
    case 0xA262: v = a32(); mem_w16(a32(), days_to_date(v)); ret(0); break;              // DateDaysToDate
    case 0xA263: ret(date_to_days(a16())); break;                                        // DateToDays
    case 0xA264: p = a32(); mem_w16(p, days_to_date(date_to_days(mem_r16(p)) + a32())); ret(0); break;
    case 0xA265: v = a32(); mem_w16(a32(), days_to_date(v / 86400)); ret(0); break;      // DateSecondsToDate
    // preferences and features
    case 0xA22E: { uint16_t ver, want; p = a32(); want = a16(); q = a32(); n = a16();    // PrefGetAppPreferencesV10
      ret(pref_get(p, 0, q, n, &ver) >= 0 && ver == want); break; }
    case 0xA22F: p = a32(); v = a16(); q = a32(); pref_set(p, 0, v, q, a16()); ret(0); break;
    case 0xA2D3: { uint16_t ver = 0, id; p = a32(); id = a16(); q = a32(); v = a32();    // PrefGetAppPreferences
      int r = pref_get(p, id | 0x4000, q, v ? mem_r16(v) : 0, &ver);
      if (r >= 0 && v) mem_w16(v, r);
      ret(r < 0 ? 0xFFFFFFFF : ver); break; }
    case 0xA2D4: { uint16_t id, ver; p = a32(); id = a16(); ver = a16(); q = a32(); n = a16(); pref_set(p, id | 0x4000, ver, q, n); ret(0); break; }
    case 0xA27B: p = a32(); v = a16(); q = a32();                                        // FtrGet
      if (p == FOURCC('p', 's', 'y', 's') && v == 1) { mem_w32(q, 0x04103000); ret(0); break; }              // Palm OS 4.1 release
      if (p == FOURCC('p', 's', 'y', 's') && v == 2) { mem_w32(q, 0x00020000); ret(0); break; }              // DragonBall VZ family
      for (n = 0; n < 12; n++) if (s_ftr[n].creator == p && s_ftr[n].num == v) { mem_w32(q, s_ftr[n].value); ret(0); return true; }
      ret(0x0C02); break;                                                                // ftrErrNoSuchFeature
    case 0xA27C: p = a32(); v = a16(); q = a32();                                        // FtrSet
      for (n = 0; n < 12 && s_ftr[n].creator && !(s_ftr[n].creator == p && s_ftr[n].num == v); n++) {}
      if (n < 12) { s_ftr[n].creator = p; s_ftr[n].num = v; s_ftr[n].value = q; }
      ret(n < 12 ? 0 : 0x0101); break;
    // events
    case 0xA11D: p = a32(); evt_get(p, a32()); break;                                    // EvtGetEvent
    case 0xA2CC: ret(s_qn > 0); break;                                                   // EvtEventAvail
    case 0xA11B: { Event e; p = a32(); e.type = mem_r16(p); e.pen_down = mem_r8(p + 2); e.taps = mem_r8(p + 3); // EvtAddEventToQueue
      e.x = mem_r16(p + 4); e.y = mem_r16(p + 6); mem_read(p + 8, e.data, 16); os_post(&e); ret(0); break; }
    case 0xA11E: p = a32(); q = a32(); n = a32(); mem_w16(p, pen.x); mem_w16(q, pen.y); mem_w8(n, pen.down); // EvtGetPen
      ret(0); break;
    case 0xA130: case 0xA132: case 0xA125: ret(0); break;                                // auto-off, Graffiti, pen flush
    case 0xA2A2: ret(0); break;                                                          // KeyCurrentState
    case 0xA234: plat_beep(a8()); ret(0); break;                                         // SndPlaySystemSound
    case 0xA233: plat_beep(-1); ret(0); break;                                           // SndDoCmd
    // rectangles
    case 0xA1C4: { p = a32(); Rect r; r.x = a16(); r.y = a16(); r.w = a16(); r.h = a16(); rect_put(p, r); ret(0); break; }
    case 0xA1C5: p = a32(); rect_put(a32(), rect_get(p)); ret(0); break;                 // RctCopyRectangle
    case 0xA1C6: { p = a32(); int d = (int16_t)a16(); Rect r = rect_get(p); rect_put(p, (Rect){r.x + d, r.y + d, r.w - 2 * d, r.h - 2 * d}); ret(0); break; }
    case 0xA1C7: { p = a32(); Rect r = rect_get(p); r.x += a16(); r.y += a16(); rect_put(p, r); ret(0); break; }
    case 0xA1C8: { int x = (int16_t)a16(), y = (int16_t)a16(); Rect r = rect_get(a32()); ret(x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h); break; }
    case 0xA1C9: { p = a32(); q = a32(); rect_put(a32(), rect_and(rect_get(p), rect_get(q))); ret(0); break; }
    case 0xAFFE: os.running = false; cpu.stop = 1; break;                                // app returned
    case 0xAFFF: call_returned(); break;
    default: return false;
  }
  return true;
}

void cpu_trap(int vec) {
  if (vec != 15) { cpu_fault(vec == -5 ? "divide by zero" : "unexpected trap", vec); return; }
  uint16_t t = mem_r16(cpu.pc); cpu.pc += 2;
  s_ap = cpu.a[7];
  if (!misc_trap(t) && !dm_trap(t) && !win_trap(t) && !ui_trap(t)) cpu_fault("unsupported call", t);
}
