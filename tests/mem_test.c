// Heap and flash-mapping test: random operations checked against a shadow copy.
#include "../src/c/mem.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static uint8_t prc[5000]; static int faults;
void plat_prc_read(uint32_t o, uint8_t *b, uint32_t n) { assert(o + n <= sizeof prc); memcpy(b, prc + o, n); }
void cpu_trap(int v) {}
void cpu_fault(const char *w, uint32_t i) { faults++; }
int main(void) {
  guest_ram = malloc(RAM_SIZE);
  for (unsigned i = 0; i < sizeof prc; i++) prc[i] = i * 7 + (i >> 8);
  mem_reset(sizeof prc);
  for (unsigned i = 0; i + 4 <= sizeof prc; i++) {
    uint32_t w = (uint32_t)prc[i] << 24 | prc[i + 1] << 16 | prc[i + 2] << 8 | prc[i + 3];
    assert(mem_r32(PRC_BASE + i) == w);
  }
  uint32_t start = heap_free_bytes(0);
  struct { uint32_t ref, size; uint8_t seed, is_h, locks; } b[100] = {0};
  srand(1); int allocs = 0, fails = 0, resizes = 0;
  for (int it = 0; it < 200000; it++) {
    int i = rand() % 100, op = rand() % 6;
    if (!b[i].ref) {
      uint32_t n = rand() % 900; int h = rand() % 4 != 0;
      uint32_t r = h ? handle_new(n) : ptr_new(n);
      if (!r) { fails++; continue; }
      b[i].ref = r; b[i].size = n; b[i].is_h = h; b[i].locks = 0; b[i].seed = rand(); allocs++;
      mem_fill(h ? handle_ptr(r) : r, b[i].seed, n);
    } else {
      uint32_t p = b[i].is_h ? handle_ptr(b[i].ref) : b[i].ref;
      assert(ptr_size(p) == b[i].size);
      for (uint32_t k = 0; k < b[i].size; k++) assert(mem_r8(p + k) == b[i].seed);
      if (op == 0) { if (b[i].is_h) handle_free(b[i].ref); else ptr_free(b[i].ref); b[i].ref = 0; }
      else if (op == 1 && b[i].is_h) { handle_lock(b[i].ref, 1); b[i].locks = 1; }
      else if (op == 2 && b[i].is_h) { handle_lock(b[i].ref, -1); b[i].locks = 0; }
      else if (op == 3) {
        uint32_t n = rand() % 900;
        if (b[i].is_h ? handle_resize(b[i].ref, n) : ptr_resize(b[i].ref, n)) {
          b[i].size = n; resizes++; mem_fill(b[i].is_h ? handle_ptr(b[i].ref) : b[i].ref, b[i].seed, n);
        }
      }
    }
  }
  for (int i = 0; i < 100; i++) if (b[i].ref) { if (b[i].is_h) handle_free(b[i].ref); else ptr_free(b[i].ref); }
  assert(heap_free_bytes(0) == start && !faults);
  mem_w8(PRC_BASE, 1); assert(faults == 1);
  printf("mem ok: %d allocs, %d refused, %d resizes, %u bytes free\n", allocs, fails, resizes, start);
}
