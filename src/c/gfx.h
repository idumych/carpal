// 160x160, 4 bits per pixel canvas (0 = white, 15 = black), held in host memory.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#define SCR_W 160
#define SCR_H 160

typedef struct { int16_t x, y, w, h; } Rect;
typedef struct { uint8_t *bits; int16_t w, h; Rect clip; } Canvas;  // two pixels per byte, left = high nibble
typedef enum { OP_SET, OP_INVERT, OP_PATTERN } GfxOp;
enum { FONT_STD, FONT_BOLD, FONT_LARGE, FONT_SYMBOL, FONT_SYMBOL11, FONT_SYMBOL7, FONT_LED, FONT_LARGE_BOLD };

typedef struct {
  Canvas *dst;
  int16_t ox, oy;         // window origin on the canvas
  uint8_t fore, back, font, underline;
  uint8_t pattern[8];
} Gfx;

extern bool gfx_dirty;
uint16_t canvas_bytes(int w, int h);
void canvas_init(Canvas *c, uint8_t *bits, int w, int h);
uint8_t canvas_get(const Canvas *c, int x, int y);
Rect rect_and(Rect a, Rect b);

void gfx_pixel(Gfx *g, int x, int y, GfxOp op, uint8_t color);
void gfx_fill(Gfx *g, Rect r, GfxOp op, uint8_t color, int radius);
void gfx_frame(Gfx *g, Rect r, int width, int radius, GfxOp op, uint8_t color);  // drawn just outside r
void gfx_line(Gfx *g, int x1, int y1, int x2, int y2, GfxOp op, uint8_t color);
int gfx_text(Gfx *g, const char *s, int len, int x, int y, uint8_t fore, int back);  // back -1: transparent
void gfx_blit(Gfx *dst, int dx, int dy, const Canvas *src, Rect r);                    // overlap safe

int font_height(int font);
int font_baseline(int font);
int font_char_width(int font, uint8_t c);
int font_width(int font, const char *s, int len);
