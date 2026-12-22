// Pebble Round 2 and Pebble Time 2 front end: screen, touch, buttons, storage and the run loop.
#include <pebble.h>
#include "os.h"

#ifdef PBL_ROUND
#define FIT 184           // whole Palm screen, corners just inside the round edge
#define FIT_Y ((PBL_DISPLAY_HEIGHT - FIT) / 2)
#define BELOW 6           // touches this far below the Palm screen still count as on it
#define ABC_X (PBL_DISPLAY_WIDTH / 2)  // below the screen: menu left of this, abc right
#define PAN_X 20          // closest the zoomed view's centre gets to the Palm screen's edges
#define PAN_Y 20
#define KEY_W 23
#define KEY_H 23
#define KBD_Y 148         // top of the keyboard; the Palm screen slides up to meet it
static const uint8_t KEYS4[5] = {52, 88, 136, 172, 208};  // edges of mode, space, enter, close
#else
#define FIT PBL_DISPLAY_WIDTH  // full width, with a bar for menu, abc and the time underneath
#define FIT_Y 0
#define BELOW 2
#define ABC_X (PBL_DISPLAY_WIDTH / 3)
#define PAN_X (PBL_DISPLAY_WIDTH / 4)
#define PAN_Y (PBL_DISPLAY_HEIGHT / 4)
#define KEY_W 20
#define KEY_H 24
#define KBD_Y (PBL_DISPLAY_HEIGHT - 4 * KEY_H)
static const uint8_t KEYS4[5] = {0, 44, 112, 156, 200};
#endif
#define ZOOM 320          // 2x: part of the screen, dragged around
#define SLICE 6000        // 68k instructions between event-loop turns
#define KEY_MENU 0x0105
#define KEY_UP 0x000B
#define KEY_DOWN 0x000C

static Window *s_window;
static Layer *s_layer;
static AppTimer *s_timer;
static ResHandle s_prc;
static const char *s_error;
static bool s_kbd, s_digits, s_zoom;
static int s_vx, s_vy, s_vs = FIT;           // where the Palm screen sits on the display, and its size there
static int s_cx = SCR_W / 2, s_cy = SCR_H / 2;  // Palm point at the centre while zoomed

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static void layout(void) {
  int y = 0;
  s_cx = clamp(s_cx, PAN_X, SCR_W - PAN_X); s_cy = clamp(s_cy, PAN_Y, SCR_H - PAN_Y);
  s_vs = s_zoom && !s_kbd ? ZOOM : FIT;
  if (s_vs == ZOOM) { s_vx = PBL_DISPLAY_WIDTH / 2 - s_cx * 2; s_vy = PBL_DISPLAY_HEIGHT / 2 - s_cy * 2; return; }
  s_vx = (PBL_DISPLAY_WIDTH - FIT) / 2; s_vy = FIT_Y;
  if (s_kbd && ui_wants_text(&y)) {  // slide so the field being typed in sits above the keyboard
    int top = KBD_Y - 43 - y * FIT / SCR_H, low = KBD_Y - FIT;
    s_vy = top < low ? low : top > s_vy ? s_vy : top;
  }
}

// ---- platform services ----
void plat_prc_read(uint32_t off, uint8_t *buf, uint32_t len) { resource_load_byte_range(s_prc, off, buf, len); }
uint32_t plat_ms(void) { time_t s; uint16_t ms; time_ms(&s, &ms); return (uint32_t)s * 1000u + ms; }
uint32_t plat_unix_local(void) {
  time_t t = time(NULL); struct tm *l = localtime(&t);
  return t + l->tm_gmtoff;
}
int plat_store_read(uint32_t key, void *buf, int cap) { return persist_exists(key) ? persist_read_data(key, buf, cap) : -1; }
bool plat_store_write(uint32_t key, const void *buf, int len) { return persist_write_data(key, buf, len) == len; }
void plat_beep(int kind) { vibes_short_pulse(); }

// ---- run loop ----
static void tick(void *ctx);
static void schedule(uint32_t ms) { if (s_timer) app_timer_cancel(s_timer); s_timer = app_timer_register(ms, tick, NULL); }
static void tick(void *ctx) {
  s_timer = NULL;
  os_run(SLICE);
  static bool alerted; int ax, ay; bool al = ui_alert(&ax, &ay);
  if (al && !alerted && s_zoom) { s_cx = ax; s_cy = ay; }  // bring a new alert into view
  alerted = al;
  if (gfx_dirty) { gfx_dirty = false; layer_mark_dirty(s_layer); }
  if (s_kbd && os.waiting && !ui_wants_text(NULL)) { s_kbd = false; layer_mark_dirty(s_layer); }
  if (os.fault) { s_error = os.fault; APP_LOG(APP_LOG_LEVEL_ERROR, "%s %lx at %lx", os.fault, (unsigned long)os.fault_info, (unsigned long)os.fault_pc); layer_mark_dirty(s_layer); return; }
  if (!os.running) { window_stack_pop_all(true); return; }
  if (!os.waiting) schedule(1);
  else if (os.wake_ms) { int32_t left = os.wake_ms - plat_ms(); schedule(left > 1 ? left : 1); }
}

// ---- keyboard: three rows, then mode, space, enter, close ----
static const char *const ROWS[2][3] = {{"qwertyuiop", "asdfghjkl", "zxcvbnm\b"}, {"1234567890", "-/:;()$&@", ".,?!'\"#\b"}};
static uint16_t kbd_hit(int x, int y) {  // character, 1 = mode, 2 = close, 0 = none
  int r = (y - KBD_Y) / KEY_H;
  if (y < KBD_Y || r > 3) return 0;
  if (r == 3) return x < KEYS4[0] ? 0 : x < KEYS4[1] ? 1 : x < KEYS4[2] ? ' ' : x < KEYS4[3] ? '\n' : x < KEYS4[4] ? 2 : 0;
  const char *k = ROWS[s_digits][r]; int n = strlen(k), left = (PBL_DISPLAY_WIDTH - n * KEY_W) / 2, i = (x - left) / KEY_W;
  return x >= left && i < n ? k[i] : 0;
}
static void kbd_key(GContext *ctx, GRect r, const char *s) {
  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_rect(ctx, grect_inset(r, GEdgeInsets(1)), 3, GCornersAll);
  graphics_draw_text(ctx, s, fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD), GRect(r.origin.x, r.origin.y - 1, r.size.w, 20), GTextOverflowModeFill, GTextAlignmentCenter, NULL);
}
static void kbd_draw(GContext *ctx) {
  graphics_context_set_text_color(ctx, GColorBlack);
  for (int r = 0; r < 3; r++) {
    const char *k = ROWS[s_digits][r]; int n = strlen(k), left = (PBL_DISPLAY_WIDTH - n * KEY_W) / 2;
    for (int i = 0; i < n; i++) { char s[2] = {k[i] == '\b' ? '<' : k[i], 0}; kbd_key(ctx, GRect(left + i * KEY_W, KBD_Y + r * KEY_H, KEY_W, KEY_H), s); }
  }
  const char *last[4] = {s_digits ? "abc" : "123", "space", "ent", "hide"};
  for (int i = 0; i < 4; i++) kbd_key(ctx, GRect(KEYS4[i], KBD_Y + 3 * KEY_H, KEYS4[i + 1] - KEYS4[i], KEY_H), last[i]);
}

// ---- drawing ----
// Magnifier: 2x view of what is under the finger, on the far side of the display from it.
#define LOUPE_W 56
#define LOUPE_H 30
static void loupe(GContext *ctx) {
  int cx = pen.x - LOUPE_W / 2, cy = pen.y - LOUPE_H / 2;
  cx = cx < 0 ? 0 : cx > SCR_W - LOUPE_W ? SCR_W - LOUPE_W : cx; cy = cy < 0 ? 0 : cy > SCR_H - LOUPE_H ? SCR_H - LOUPE_H : cy;
  GRect box = GRect((PBL_DISPLAY_WIDTH - LOUPE_W * 2) / 2, s_vy + pen.y * FIT / SCR_H > 100 ? 14 : PBL_DISPLAY_HEIGHT - 14 - LOUPE_H * 2, LOUPE_W * 2, LOUPE_H * 2);
  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_rect(ctx, grect_inset(box, GEdgeInsets(-3)), 4, GCornersAll);
  GBitmap *fb = graphics_capture_frame_buffer(ctx);
  if (!fb) return;
  for (int y = 0; y < box.size.h; y++) {
    GBitmapDataRowInfo row = gbitmap_get_data_row_info(fb, box.origin.y + y);
    for (int x = 0; x < box.size.w; x++) {
      static const uint8_t LV[4] = {0xFF, 0xEA, 0xD5, 0xC0};
      int px = box.origin.x + x;
      if (px >= row.min_x && px <= row.max_x) row.data[px] = LV[(canvas_get(&screen, cx + x / 2, cy + y / 2) + 2) / 5];
    }
  }
  graphics_release_frame_buffer(ctx, fb);
}
static void draw(Layer *layer, GContext *ctx) {
  graphics_context_set_fill_color(ctx, GColorDarkGray);
  graphics_fill_rect(ctx, layer_get_bounds(layer), 0, GCornerNone);
  graphics_context_set_text_color(ctx, GColorWhite);
  if (s_error) {
    static char msg[80];
    snprintf(msg, sizeof msg, "%s\n%lx", s_error, (unsigned long)os.fault_info);
    graphics_draw_text(ctx, msg, fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD), GRect(30, PBL_DISPLAY_HEIGHT / 2 - 40, PBL_DISPLAY_WIDTH - 60, 80), GTextOverflowModeWordWrap, GTextAlignmentCenter, NULL);
    return;
  }
  layout();
  bool plain = !s_kbd && s_vs == FIT;
  char now[8]; if (plain) clock_copy_time_string(now, sizeof now);
#ifdef PBL_ROUND
  if (plain) graphics_draw_text(ctx, now, fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD), GRect(80, 4, 100, 28), GTextOverflowModeFill, GTextAlignmentCenter, NULL);
  if (plain) graphics_draw_text(ctx, ui_wants_text(NULL) ? "menu | abc" : "menu", fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD), GRect(80, 223, 100, 24), GTextOverflowModeFill, GTextAlignmentCenter, NULL);
#else
  if (plain) {
    GFont f = fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD); int w = PBL_DISPLAY_WIDTH / 3;
    graphics_draw_text(ctx, "menu", f, GRect(0, FIT + 2, w, 24), GTextOverflowModeFill, GTextAlignmentCenter, NULL);
    if (ui_wants_text(NULL)) graphics_draw_text(ctx, "abc", f, GRect(w, FIT + 2, w, 24), GTextOverflowModeFill, GTextAlignmentCenter, NULL);
    graphics_draw_text(ctx, now, f, GRect(w * 2, FIT + 2, w, 24), GTextOverflowModeFill, GTextAlignmentCenter, NULL);
  }
#endif

  // Pebble has four grey levels: pick one per Palm shade, dithering the ones in between.
  static const uint8_t LEVEL[4] = {0xFF, 0xEA, 0xD5, 0xC0};  // white, light, dark, black
  static const uint8_t BAYER[4] = {0, 3, 4, 1};
  GBitmap *fb = graphics_capture_frame_buffer(ctx);
  if (!fb) return;
  int bottom = s_kbd ? KBD_Y : PBL_DISPLAY_HEIGHT, step = SCR_W * 256 / s_vs;
  for (int y = s_vy < 0 ? 0 : s_vy; y < bottom && y < s_vy + s_vs; y++) {
    GBitmapDataRowInfo row = gbitmap_get_data_row_info(fb, y);
    int sy = (y - s_vy) * step + step / 2 - 128; if (sy < 0) sy = 0;
    int y0 = s_vs == ZOOM ? (y - s_vy) / 2 : sy >> 8, fy = sy & 255, y1 = y0 < SCR_H - 1 ? y0 + 1 : y0;
    const uint8_t *a = screen.bits + y0 * (SCR_W / 2), *b = screen.bits + y1 * (SCR_W / 2);
    int from = s_vx > row.min_x ? s_vx : row.min_x, to = s_vx + s_vs - 1 < row.max_x ? s_vx + s_vs - 1 : row.max_x;
    #define PX(p, i) ((i) & 1 ? (p)[(i) / 2] & 15 : (p)[(i) / 2] >> 4)
    for (int x = from; x <= to; x++) {
      int v;
      if (s_vs == ZOOM) { int i = (x - s_vx) / 2; v = PX(a, i); }
      else {  // blend neighbours, so thin strokes keep their weight when scaled
        int sx = (x - s_vx) * step + step / 2 - 128; if (sx < 0) sx = 0;
        int i = sx >> 8, fx = sx & 255, j = i < SCR_W - 1 ? i + 1 : i;
        v = ((PX(a, i) * (256 - fx) + PX(a, j) * fx) * (256 - fy) + (PX(b, i) * (256 - fx) + PX(b, j) * fx) * fy + 32768) >> 16;
      }
      v = (v + BAYER[(y & 1) * 2 + (x & 1)]) / 5;
      row.data[x] = LEVEL[v > 3 ? 3 : v];
    }
  }
  graphics_release_frame_buffer(ctx, fb);
  if (s_kbd) kbd_draw(ctx);
  if (pen.down && s_vs == FIT) loupe(ctx);
}

// ---- input ----
static void key(uint16_t chr) { os_key(chr); schedule(1); }
static void touch(const TouchEvent *e, void *ctx) {
  static bool on_menu;
  if (s_kbd && e->y >= KBD_Y && !pen.down) {
    if (e->type != TouchEvent_Touchdown) return;
    uint16_t k = kbd_hit(e->x, e->y);
    if (k == 1) s_digits = !s_digits; else if (k == 2) s_kbd = false; else if (k) os_key(k);
    layer_mark_dirty(s_layer); schedule(1); return;
  }
  layout();
  int x = (e->x - s_vx) * SCR_W / s_vs, y = (e->y - s_vy) * SCR_H / s_vs;
  int px = x < 0 ? 0 : x >= SCR_W ? SCR_W - 1 : x, py = y < 0 ? 0 : y >= SCR_H ? SCR_H - 1 : y;
  if (s_vs == ZOOM) {  // drag moves the view, a tap that stays put is a pen tap
    static int sx, sy, ox, oy; static bool moved;
    if (e->type == TouchEvent_Touchdown) { sx = e->x; sy = e->y; ox = s_cx; oy = s_cy; moved = false; return; }
    int dx = e->x - sx, dy = e->y - sy;
    if (dx * dx + dy * dy > 12 * 12) moved = true;
    if (moved) {
      s_cx = ox - dx / 2; s_cy = oy - dy / 2;  // layout() keeps these in range
      layer_mark_dirty(s_layer); return;
    }
    if (e->type == TouchEvent_Liftoff) { os_pen(true, px, py); os_pen(false, px, py); schedule(1); }
    return;
  }
  // Touches just outside the Palm screen still count, so buttons along its edge are reachable.
  bool in = e->x >= s_vx - 14 && e->x < s_vx + FIT + 14 && e->y >= s_vy - 8 && e->y < s_vy + FIT + BELOW;
  if (e->type == TouchEvent_Touchdown) { on_menu = !in && e->y > s_vy + FIT; if (in) os_pen(true, px, py); }
  else if (e->type == TouchEvent_PositionUpdate) { if (pen.down) os_pen(true, px, py); }
  else { if (pen.down) os_pen(false, px, py); else if (on_menu && e->y > s_vy + FIT) { if (ui_wants_text(NULL) && e->x > ABC_X) s_kbd = true; else os_key(KEY_MENU); layer_mark_dirty(s_layer); } on_menu = false; }
  layer_mark_dirty(s_layer);  // magnifier
  schedule(1);
}
// Back asks the app to quit; apps may ignore that inside a dialog, so a second press always leaves.
static void on_back(ClickRecognizerRef r, void *c) {
  static bool asked;
  if (s_kbd) { s_kbd = false; layer_mark_dirty(s_layer); return; }
  if (asked || s_error || !os.running) { window_stack_pop_all(true); return; }
  asked = true; os_stop_app(); schedule(1);
}
static void on_up(ClickRecognizerRef r, void *c) { key(KEY_UP); }
static void on_down(ClickRecognizerRef r, void *c) { key(KEY_DOWN); }
static void on_select(ClickRecognizerRef r, void *c) {  // zoom in and out
  if (s_kbd) return;
  if (pen.down) { os_pen(false, -99, -99); schedule(1); }
  s_zoom = !s_zoom; layer_mark_dirty(s_layer);
}
static void clicks(void *ctx) {
  window_single_click_subscribe(BUTTON_ID_BACK, on_back);
  window_single_repeating_click_subscribe(BUTTON_ID_UP, 150, on_up);
  window_single_repeating_click_subscribe(BUTTON_ID_DOWN, 150, on_down);
  window_single_click_subscribe(BUTTON_ID_SELECT, on_select);
}
static void minute(struct tm *t, TimeUnits u) { layer_mark_dirty(s_layer); }

int main(void) {
  s_window = window_create();
  window_set_click_config_provider(s_window, clicks);
  Layer *root = window_get_root_layer(s_window);
  s_layer = layer_create(layer_get_bounds(root));
  layer_set_update_proc(s_layer, draw);
  layer_add_child(root, s_layer);
  window_stack_push(s_window, true);
  APP_LOG(APP_LOG_LEVEL_INFO, "heap before guest RAM: %u", (unsigned)heap_bytes_free());
  guest_ram = malloc(RAM_SIZE);
  s_prc = resource_get_handle(RESOURCE_ID_APP_PRC);
  if (!guest_ram) s_error = "not enough memory";
  else if (!os_launch(resource_size(s_prc))) s_error = "not a Palm app";
  APP_LOG(APP_LOG_LEVEL_INFO, "heap after launch: %u", (unsigned)heap_bytes_free());
  touch_service_subscribe(touch, NULL);
  tick_timer_service_subscribe(MINUTE_UNIT, minute);
  if (!s_error) schedule(1);
  app_event_loop();
  touch_service_unsubscribe();
  free(guest_ram);
  layer_destroy(s_layer); window_destroy(s_window);
}
