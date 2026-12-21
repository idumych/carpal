// Flat-memory build of the CPU core for tests/cpu_fuzz.py.
#include "../src/c/m68k.h"
#include <string.h>
uint8_t ram[0x20000]; int trapped;
#define M(a) ram[(a) & 0x1FFFF]
uint8_t mem_r8(uint32_t a) { return M(a); }
uint16_t mem_r16(uint32_t a) { return M(a) << 8 | M(a + 1); }
uint32_t mem_r32(uint32_t a) { return (uint32_t)mem_r16(a) << 16 | mem_r16(a + 2); }
void mem_w8(uint32_t a, uint8_t v) { M(a) = v; }
void mem_w16(uint32_t a, uint16_t v) { M(a) = v >> 8; M(a + 1) = v; }
void mem_w32(uint32_t a, uint32_t v) { mem_w16(a, v >> 16); mem_w16(a + 2, v); }
void cpu_trap(int v) { trapped = 1; cpu.stop = 1; }
void cpu_fault(const char *w, uint32_t i) { trapped = 2; cpu.stop = 1; }
int go(uint32_t *r, int ccr) {
  memcpy(cpu.d, r, 32); memcpy(cpu.a, r + 8, 32); cpu.pc = r[16]; m68k_set_ccr(ccr);
  trapped = 0; m68k_run(1);
  memcpy(r, cpu.d, 32); memcpy(r + 8, cpu.a, 32); r[16] = cpu.pc;
  return trapped ? -trapped : m68k_ccr();
}
