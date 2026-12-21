// 68000 interpreter (user-mode subset used by Palm OS applications).
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
  uint32_t d[8], a[8], pc;
  uint8_t x, n, z, v, c;  // each 0 or 1
  uint8_t stop;           // set to leave m68k_run() after this instruction
} M68k;

extern M68k cpu;

// Supplied by the memory system.
uint8_t mem_r8(uint32_t addr);
uint16_t mem_r16(uint32_t addr);
uint32_t mem_r32(uint32_t addr);
void mem_w8(uint32_t addr, uint8_t v);
void mem_w16(uint32_t addr, uint16_t v);
void mem_w32(uint32_t addr, uint32_t v);

// Supplied by the OS layer. pc is already past the trap instruction.
void cpu_trap(int vector);
void cpu_fault(const char *why, uint32_t info);

// Runs until cpu.stop or the budget is used. Returns instructions executed.
int m68k_run(int budget);
uint8_t m68k_ccr(void);
void m68k_set_ccr(uint8_t ccr);
