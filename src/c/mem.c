#include "mem.h"
#include <string.h>

uint8_t *guest_ram;
uint32_t prc_size;

// ---- flash page cache ----
#define PAGE_SIZE (1u << PAGE_BITS)
static uint8_t s_page[PAGE_COUNT][PAGE_SIZE];
static uint32_t s_tag[PAGE_COUNT], s_used[PAGE_COUNT], s_clock;
static int s_last;

static const uint8_t *page_for(uint32_t off) {
  uint32_t tag = (off >> PAGE_BITS) + 1;
  if (s_tag[s_last] == tag) return s_page[s_last];
  int victim = 0;
  s_clock++;
  for (int i = 0; i < PAGE_COUNT; i++) {
    if (s_tag[i] == tag) { s_used[i] = s_clock; s_last = i; return s_page[i]; }
    if (s_used[i] < s_used[victim]) victim = i;
  }
  uint32_t start = (tag - 1) << PAGE_BITS, len = prc_size - start;
  if (len > PAGE_SIZE) len = PAGE_SIZE;
  plat_prc_read(start, s_page[victim], len);
  s_tag[victim] = tag; s_used[victim] = s_clock; s_last = victim;
  return s_page[victim];
}

static void bad(const char *why, uint32_t a) { cpu.stop = 1; cpu_fault(why, a); }

// ---- access ----
uint8_t mem_r8(uint32_t a) {
  uint32_t o = a - RAM_BASE;
  if (o < RAM_SIZE) return guest_ram[o];
  o = a - PRC_BASE;
  if (o < prc_size) return page_for(o)[o & (PAGE_SIZE - 1)];
  bad("bad read", a);
  return 0;
}
uint16_t mem_r16(uint32_t a) {
  uint32_t o = a - RAM_BASE;
  if (o < RAM_SIZE - 1) return guest_ram[o] << 8 | guest_ram[o + 1];
  o = a - PRC_BASE;
  if (o < prc_size && (o & (PAGE_SIZE - 1)) != PAGE_SIZE - 1) {
    const uint8_t *p = page_for(o) + (o & (PAGE_SIZE - 1));
    return p[0] << 8 | p[1];
  }
  uint16_t hi = mem_r8(a);
  return hi << 8 | mem_r8(a + 1);
}
uint32_t mem_r32(uint32_t a) {
  uint32_t hi = mem_r16(a);
  return hi << 16 | mem_r16(a + 2);
}
void mem_w8(uint32_t a, uint8_t v) {
  uint32_t o = a - RAM_BASE;
  if (o < RAM_SIZE) guest_ram[o] = v; else bad("bad write", a);
}
void mem_w16(uint32_t a, uint16_t v) { mem_w8(a, v >> 8); mem_w8(a + 1, v); }
void mem_w32(uint32_t a, uint32_t v) { mem_w16(a, v >> 16); mem_w16(a + 2, v); }

static bool in_ram(uint32_t a, uint32_t len) {
  uint32_t o = a - RAM_BASE;
  return o < RAM_SIZE && len <= RAM_SIZE - o;
}
void mem_read(uint32_t a, void *dst, uint32_t len) {
  uint8_t *d = dst;
  if (in_ram(a, len)) { memcpy(d, guest_ram + (a - RAM_BASE), len); return; }
  while (len-- && !cpu.stop) *d++ = mem_r8(a++);
}
void mem_write(uint32_t a, const void *src, uint32_t len) {
  if (!in_ram(a, len)) { if (len) bad("bad write", a); return; }
  memcpy(guest_ram + (a - RAM_BASE), src, len);
}
void mem_copy(uint32_t d, uint32_t s, uint32_t len) {
  if (!in_ram(d, len)) { if (len) bad("bad write", d); return; }
  if (in_ram(s, len)) memmove(guest_ram + (d - RAM_BASE), guest_ram + (s - RAM_BASE), len);
  else mem_read(s, guest_ram + (d - RAM_BASE), len);
}
void mem_fill(uint32_t a, uint8_t v, uint32_t len) {
  if (!in_ram(a, len)) { if (len) bad("bad write", a); return; }
  memset(guest_ram + (a - RAM_BASE), v, len);
}
uint32_t mem_strlen(uint32_t a) {
  uint32_t n = 0;
  while (mem_r8(a + n) && !cpu.stop) n++;
  return n;
}
void mem_gets(uint32_t a, char *dst, uint32_t cap) {
  uint32_t n = 0;
  if (a) while (n + 1 < cap && !cpu.stop && (dst[n] = mem_r8(a + n))) n++;
  dst[n] = 0;
}

// ---- heap ----
// RAM: unused guard | handle table | chunks | stack (top).
// Chunk header, 8 bytes: total size (32), handle index + 1 or 0 (16), lock count (8), slack (8).
// Slack 0xFF marks a free chunk; otherwise it is total - header - requested size.
#define TABLE (RAM_BASE + 16)
#define HEAP (TABLE + HANDLE_COUNT * 4)
#define HEAP_END (RAM_BASE + RAM_SIZE - STACK_SIZE)
#define HDR 8
#define C_SIZE(c) mem_r32(c)
#define C_OWNER(c) mem_r16((c) + 4)
#define C_LOCK(c) mem_r8((c) + 6)
#define C_SLACK(c) mem_r8((c) + 7)

static void chunk_set(uint32_t c, uint32_t size, uint16_t owner, uint8_t slack) {
  mem_w32(c, size); mem_w16(c + 4, owner); mem_w8(c + 6, 0); mem_w8(c + 7, slack);
}

void mem_reset(uint32_t new_prc_size) {
  prc_size = new_prc_size;
  memset(s_tag, 0, sizeof s_tag); memset(s_used, 0, sizeof s_used);
  s_clock = 0; s_last = 0;
  memset(guest_ram, 0, RAM_SIZE);
  chunk_set(HEAP, HEAP_END - HEAP, 0, 0xFF);
}

static void merge_free(void) {
  for (uint32_t c = HEAP; c < HEAP_END;) {
    uint32_t next = c + C_SIZE(c);
    if (next < HEAP_END && C_SLACK(c) == 0xFF && C_SLACK(next) == 0xFF) mem_w32(c, C_SIZE(c) + C_SIZE(next));
    else c = next;
  }
}

static uint32_t total_for(uint32_t size) { return (size + HDR + 3) & ~3u; }

static void trim(uint32_t c, uint32_t need) {  // give the tail of c back if it can hold a chunk
  uint32_t have = C_SIZE(c);
  if (have - need >= HDR + 4) { mem_w32(c, need); chunk_set(c + need, have - need, 0, 0xFF); merge_free(); }
}

// Slide unlocked handle chunks down so free space becomes contiguous.
static void compact(void) {
  merge_free();
  for (uint32_t c = HEAP; c < HEAP_END;) {
    uint32_t size = C_SIZE(c), next = c + size;
    if (C_SLACK(c) == 0xFF && next < HEAP_END && C_OWNER(next) && !C_LOCK(next)) {
      uint32_t moved = C_SIZE(next); uint16_t owner = C_OWNER(next);
      mem_copy(c, next, moved);
      mem_w32(TABLE + (owner - 1) * 4, c + HDR);
      chunk_set(c + moved, size, 0, 0xFF);
      merge_free();
      c += moved;
    } else c = next;
  }
}

static uint32_t alloc(uint32_t size, uint16_t owner) {
  if (size > RAM_SIZE) return 0;
  uint32_t need = total_for(size);
  for (int pass = 0; pass < 2; pass++) {
    for (uint32_t c = HEAP; c < HEAP_END; c += C_SIZE(c)) {
      if (C_SLACK(c) != 0xFF || C_SIZE(c) < need) continue;
      mem_w8(c + 7, 0);  // in use, or trim would merge the tail back
      trim(c, need);
      mem_w16(c + 4, owner); mem_w8(c + 6, 0); mem_w8(c + 7, C_SIZE(c) - HDR - size);
      return c + HDR;
    }
    compact();
  }
  return 0;
}

uint32_t ptr_new(uint32_t size) { return alloc(size, 0); }
void ptr_free(uint32_t p) {
  if (!in_ram(p, 0) || p < HEAP + HDR) return;
  uint16_t owner = C_OWNER(p - HDR);
  if (owner) mem_w32(TABLE + (owner - 1) * 4, 0);
  mem_w16(p - HDR + 4, 0); mem_w8(p - HDR + 7, 0xFF);
  merge_free();
}

uint32_t ptr_size(uint32_t p) {
  if (in_ram(p, 0) && p >= HEAP + HDR) return C_SIZE(p - HDR) - HDR - C_SLACK(p - HDR);
  uint32_t off = p - PRC_BASE, n = prc_size > 78 ? mem_r16(PRC_BASE + 76) : 0;
  for (uint32_t i = 0; i < n; i++) {
    uint32_t start = mem_r32(PRC_BASE + 78 + i * 10 + 6);
    if (start == off) return (i + 1 < n ? mem_r32(PRC_BASE + 78 + i * 10 + 16) : prc_size) - start;
  }
  return 0;
}

bool ptr_resize(uint32_t p, uint32_t size) {
  if (!in_ram(p, 0) || size > RAM_SIZE) return false;
  uint32_t c = p - HDR, need = total_for(size);
  uint32_t next = c + C_SIZE(c);
  if (C_SIZE(c) < need && next < HEAP_END && C_SLACK(next) == 0xFF && C_SIZE(c) + C_SIZE(next) >= need)
    mem_w32(c, C_SIZE(c) + C_SIZE(next));
  if (C_SIZE(c) < need) return false;
  mem_w8(c + 7, 0);  // in use while trimming
  trim(c, need);
  mem_w8(c + 7, C_SIZE(c) - HDR - size);
  return true;
}

uint32_t handle_wrap(uint32_t p) {
  if (!p) return 0;
  for (int i = 0; i < HANDLE_COUNT; i++) if (!mem_r32(TABLE + i * 4)) { mem_w32(TABLE + i * 4, p); return TABLE + i * 4; }
  return 0;
}
uint32_t handle_new(uint32_t size) {
  uint32_t h = handle_wrap(1);  // reserve the slot first: alloc may compact
  if (!h) return 0;
  uint32_t p = alloc(size, (h - TABLE) / 4 + 1);
  mem_w32(h, p);
  return p ? h : 0;
}
uint32_t handle_ptr(uint32_t h) {
  if (h < TABLE || h >= HEAP || (h & 3)) { bad("bad handle", h); return 0; }
  return mem_r32(h);
}
void handle_free(uint32_t h) {
  uint32_t p = handle_ptr(h);
  if (in_ram(p, 0)) ptr_free(p);
  mem_w32(h, 0);
}
void handle_lock(uint32_t h, int delta) {
  uint32_t p = handle_ptr(h);
  if (!in_ram(p, 0) || p < HEAP + HDR) return;
  int n = C_LOCK(p - HDR) + delta;
  mem_w8(p - HDR + 6, n < 0 ? 0 : n);
}
bool handle_resize(uint32_t h, uint32_t size) {
  uint32_t p = handle_ptr(h);
  if (ptr_resize(p, size)) return true;
  if (!in_ram(p, 0) || C_LOCK(p - HDR)) return false;
  uint16_t owner = C_OWNER(p - HDR);
  uint32_t old = ptr_size(p), q = alloc(size, owner);
  if (!q) return false;
  p = handle_ptr(h);  // alloc may have moved the old block
  if (p == q) return false;
  mem_copy(q, p, old < size ? old : size);
  mem_w16(p - HDR + 4, 0); mem_w8(p - HDR + 7, 0xFF);
  mem_w32(h, q);
  merge_free();
  return true;
}
uint32_t handle_of(uint32_t p) {
  for (int i = 0; i < HANDLE_COUNT; i++) if (mem_r32(TABLE + i * 4) == p) return TABLE + i * 4;
  return 0;
}
uint32_t heap_free_bytes(uint32_t *largest) {
  uint32_t total = 0, best = 0;
  for (uint32_t c = HEAP; c < HEAP_END; c += C_SIZE(c)) if (C_SLACK(c) == 0xFF) {
    uint32_t n = C_SIZE(c) - HDR; total += n; if (n > best) best = n;
  }
  if (largest) *largest = best;
  return total;
}

// ---- resources ----
static uint32_t prc_entry(uint32_t i, uint32_t n, uint32_t *size) {
  uint32_t e = PRC_BASE + 78 + i * 10, start = mem_r32(e + 6);
  if (size) *size = (i + 1 < n ? mem_r32(e + 16) : prc_size) - start;
  return PRC_BASE + start;
}
uint32_t prc_find(uint32_t type, uint16_t id, uint32_t *size) {
  uint32_t n = prc_size > 78 ? mem_r16(PRC_BASE + 76) : 0;
  for (uint32_t i = 0; i < n; i++) {
    uint32_t e = PRC_BASE + 78 + i * 10;
    if (mem_r32(e) == type && mem_r16(e + 4) == id) return prc_entry(i, n, size);
  }
  return 0;
}
uint32_t prc_nth(uint32_t type, uint16_t index, uint32_t *size) {
  uint32_t n = prc_size > 78 ? mem_r16(PRC_BASE + 76) : 0;
  for (uint32_t i = 0; i < n; i++)
    if (mem_r32(PRC_BASE + 78 + i * 10) == type && !index--) return prc_entry(i, n, size);
  return 0;
}
