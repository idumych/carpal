// Draws a test card as a PGM on stdout.
#include "../src/c/gfx.h"
#include <stdio.h>
#include <string.h>
static uint8_t bits[80 * 160];
static void t(Gfx *g, const char *s, int x, int y) { gfx_text(g, s, strlen(s), x, y, 15, -1); }
int main(void) {
  Canvas c; canvas_init(&c, bits, 160, 160);
  Gfx g = {.dst = &c, .fore = 15, .pattern = {0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55}};
  t(&g, "ABCDEFGHIJKLMNOPQRSTUVWXYZ", 2, 2); t(&g, "abcdefghijklmnopqrstuvwxyz", 2, 13);
  t(&g, "0123456789 !\"#$%&'()*+,-./:;<=>?@", 2, 24); t(&g, "[\\]^_`{|}~ The quick brown fox.", 2, 35);
  g.font = FONT_BOLD; t(&g, "Bold: jumps over 13 lazy dogs", 2, 47);
  g.font = FONT_LARGE; t(&g, "Large: Wrist time", 2, 59);
  g.font = FONT_LED; t(&g, "10:42", 100, 57); g.font = 0;
  for (int i = 0; i < 16; i++) gfx_fill(&g, (Rect){i * 10, 80, 10, 8}, OP_SET, i, 0);
  for (int i = 0; i < 6; i++) gfx_frame(&g, (Rect){4 + i * 26, 94, 20, 14}, 1 + i % 2, i * 2, OP_SET, 15);
  gfx_fill(&g, (Rect){4, 114, 40, 20}, OP_PATTERN, 0, 6); gfx_fill(&g, (Rect){50, 114, 40, 20}, OP_SET, 15, 4);
  gfx_text(&g, "Invert", 6, 56, 118, 0, -1); gfx_fill(&g, (Rect){80, 118, 30, 12}, OP_INVERT, 0, 0);
  for (int i = 0; i < 8; i++) gfx_line(&g, 135, 124, 120 + i * 5, i & 1 ? 112 : 136, OP_SET, 15);
  gfx_blit(&g, 5, 138, &c, (Rect){2, 2, 100, 20});
  puts("P5 160 160 255"); for (int y = 0; y < 160; y++) for (int x = 0; x < 160; x++) putchar(255 - 17 * canvas_get(&c, x, y));
  return 0;
}
