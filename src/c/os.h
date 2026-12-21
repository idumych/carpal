// Palm OS calls implemented natively. Guest structures keep their 68k layout in guest RAM.
#pragma once
#include "gfx.h"
#include "mem.h"

typedef struct { uint16_t type; uint8_t pen_down, taps; int16_t x, y; uint8_t data[16]; } Event;
enum { EV_NIL, EV_PEN_DOWN, EV_PEN_UP, EV_PEN_MOVE, EV_KEY, EV_WIN_ENTER, EV_WIN_EXIT, EV_CTL_ENTER, EV_CTL_EXIT,
  EV_CTL_SELECT, EV_CTL_REPEAT, EV_LST_ENTER, EV_LST_SELECT, EV_LST_EXIT, EV_POP_SELECT, EV_FLD_ENTER,
  EV_FLD_HEIGHT, EV_FLD_CHANGED, EV_TBL_ENTER, EV_TBL_SELECT, EV_DAY_SELECT, EV_MENU, EV_APP_STOP, EV_FRM_LOAD,
  EV_FRM_OPEN, EV_FRM_GOTO, EV_FRM_UPDATE, EV_FRM_SAVE, EV_FRM_CLOSE, EV_TITLE_ENTER, EV_TITLE_SELECT, EV_TBL_EXIT };

typedef struct { bool running, waiting; uint32_t wake_ms; const char *fault; uint32_t fault_info, fault_pc; bool storage_full; } OsState;
extern OsState os;
extern Gfx win;              // current draw window
extern Canvas screen;

// Platform services.
uint32_t plat_ms(void);
uint32_t plat_unix_local(void);
int plat_store_read(uint32_t key, void *buf, int cap);   // -1 if absent
bool plat_store_write(uint32_t key, const void *buf, int len);
void plat_beep(int kind);

bool os_launch(uint32_t size);          // false if the .prc is unusable
void os_run(int budget);                // no-op while waiting for an event
void os_pen(bool down, int x, int y);
void os_key(uint16_t chr);
void os_stop_app(void);                 // asks the app to quit

// Shared by the os_*.c files. Arguments are read in order from the guest stack.
uint8_t a8(void); uint16_t a16(void); uint32_t a32(void);
void ret(uint32_t v);                   // D0 and A0
void os_post(const Event *e);
void ev_put16(Event *e, int off, uint16_t v);
void ev_put32(Event *e, int off, uint32_t v);
bool os_next(Event *e);                  // takes the next queued event
void os_block(uint32_t ms);             // retry this call when input arrives, or after ms (0 = no limit)
extern struct { bool down; int16_t x, y; } pen;
typedef void (*Cont)(uint32_t *ctx, uint32_t result);
// Calls guest code; cont runs when it returns. args are pushed so args[0] is the first parameter.
void os_call(uint32_t fn, const uint32_t *args, const uint8_t *sizes, int n, Cont cont, const uint32_t ctx[4]);
Rect rect_get(uint32_t p); void rect_put(uint32_t p, Rect r);
uint32_t win_display(void); uint32_t win_current(void); void win_set(uint32_t w);
void win_frame(Rect r, uint16_t frame, GfxOp op, uint8_t color);
void win_bitmap(uint32_t bitmap, int x, int y);
bool win_trap(uint16_t t);
bool ui_trap(uint16_t t);
bool dm_trap(uint16_t t); void dm_reset(void);
int32_t pref_get(uint32_t creator, uint16_t id, uint32_t buf, uint32_t cap, uint16_t *version);  // full size, or -1
bool pref_set(uint32_t creator, uint16_t id, uint16_t version, uint32_t buf, uint32_t n);
bool ui_wants_text(int *y);             // an editable field has the focus; y: its middle, on screen
bool ui_alert(int *x, int *y);          // an alert is showing; its centre
void win_reset(void); void ui_reset(void);
