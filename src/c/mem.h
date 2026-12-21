// Guest address space: a small RAM block plus the app's .prc mapped read-only from flash.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "m68k.h"

#define FOURCC(a, b, c, d) ((uint32_t)(a) << 24 | (b) << 16 | (c) << 8 | (d))
#define RAM_BASE 0x00010000u
#define RAM_SIZE (48 * 1024)
#define PRC_BASE 0x10000000u
#define PAGE_BITS 10
#define PAGE_COUNT 8
#define HANDLE_COUNT 256
#define STACK_SIZE 4096

extern uint8_t *guest_ram;       // RAM_SIZE bytes, allocated by the platform
extern uint32_t prc_size;
void plat_prc_read(uint32_t off, uint8_t *buf, uint32_t len);

void mem_reset(uint32_t new_prc_size);
void mem_read(uint32_t addr, void *dst, uint32_t len);
void mem_write(uint32_t addr, const void *src, uint32_t len);
void mem_copy(uint32_t dst, uint32_t src, uint32_t len);  // handles overlap
void mem_fill(uint32_t addr, uint8_t v, uint32_t len);
uint32_t mem_strlen(uint32_t addr);
void mem_gets(uint32_t addr, char *dst, uint32_t cap);     // always terminates

// Heap. Pointers and handles are guest addresses; 0 means failure.
uint32_t ptr_new(uint32_t size);
void ptr_free(uint32_t p);
uint32_t ptr_size(uint32_t p);
bool ptr_resize(uint32_t p, uint32_t size);                // in place only
uint32_t handle_new(uint32_t size);
uint32_t handle_wrap(uint32_t p);                          // handle to an existing address
void handle_free(uint32_t h);
uint32_t handle_ptr(uint32_t h);
bool handle_resize(uint32_t h, uint32_t size);
uint32_t handle_of(uint32_t p);
void handle_lock(uint32_t h, int delta);
uint32_t heap_free_bytes(uint32_t *largest);

// Resources in the running .prc.
uint32_t prc_find(uint32_t type, uint16_t id, uint32_t *size);  // guest address or 0
uint32_t prc_nth(uint32_t type, uint16_t index, uint32_t *size);
