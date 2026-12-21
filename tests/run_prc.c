// PC runner. usage: run_prc app.prc [script]   script: "t X Y" tap, "k CODE" key, "w MS" wait, "s FILE" screenshot, "m SEED COUNT" random taps and keys, "r" quit and relaunch, "d X Y" press or drag, "u X Y" release, "q" quit
#include "../src/c/os.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static uint8_t *file; static uint32_t ms = 1000;
static struct { uint32_t key; int len; uint8_t b[256]; } store[256];
void plat_prc_read(uint32_t o, uint8_t *b, uint32_t n) { memcpy(b, file + o, n); }
uint32_t plat_ms(void) { return ms; }
uint32_t plat_unix_local(void) { return 1797800000u + ms / 1000; }
int plat_store_read(uint32_t k, void *b, int cap) { for (int i = 0; i < 256; i++) if (store[i].len && store[i].key == k) { int n = store[i].len < cap ? store[i].len : cap; memcpy(b, store[i].b, n); return n; } return -1; }
bool plat_store_write(uint32_t k, const void *b, int n) { int j = -1; for (int i = 255; i >= 0; i--) if (!store[i].len || store[i].key == k) j = i; if (j < 0 || n > 256) return false; store[j].key = k; store[j].len = n; memcpy(store[j].b, b, n); return true; }
void plat_beep(int k) {}
static void settle(void) { for (int i = 0; i < 400 && os.running && !(os.waiting && !os.wake_ms); i++) { os_run(20000); ms += 5; if (os.waiting && os.wake_ms - ms > 50000) break; } }
static void shot(const char *f) { FILE *o = fopen(f, "wb"); fprintf(o, "P5 160 160 255\n"); for (int y = 0; y < 160; y++) for (int x = 0; x < 160; x++) fputc(255 - 17 * canvas_get(&screen, x, y), o); fclose(o); }
int main(int argc, char **argv) {
  FILE *f = fopen(argv[1], "rb"); fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f);
  file = malloc(n); if (fread(file, 1, n, f) != (size_t)n) return 2;
  guest_ram = malloc(RAM_SIZE);
  if (!os_launch(n)) { puts("cannot launch"); return 2; }
  settle();
  char line[200], arg[180]; int x, y; FILE *s = argc > 2 ? fopen(argv[2], "r") : NULL;
  while (s && !os.fault && fgets(line, sizeof line, s)) {
    if (sscanf(line, "t %d %d", &x, &y) == 2) { os_pen(true, x, y); settle(); os_pen(false, x, y); }
    else if (sscanf(line, "d %d %d", &x, &y) == 2) os_pen(true, x, y);
    else if (sscanf(line, "u %d %d", &x, &y) == 2) os_pen(false, x, y);
    else if (sscanf(line, "f %d %d", &x, &y) == 2) { os_pen(true, x, y); os_pen(false, x, y); }  // too quick to see held
    else if (sscanf(line, "k %i", &x) == 1) os_key(x);
    else if (sscanf(line, "m %d %d", &x, &y) == 2) {
      srand(x); uint32_t low = ~0u;
      while (y-- && os.running && !os.fault) {
        int a = rand() % 160, b = rand() % 160, r = rand() % 20;
        if (r < 3) os_key((int[]){0x105, 11, 12}[r]); else if (r == 3) os_key('a' + rand() % 26);
        else { if (r < 10) b = 140 + rand() % 18; else if (r < 12) b = rand() % 13; os_pen(true, a, b); settle(); os_pen(false, a, b); }
        settle(); uint32_t fr = heap_free_bytes(0); if (fr < low) low = fr;
      }
      printf("monkey %d: lowest heap %u%s\n", x, low, os.running ? "" : ", app ended");
    }
    else if (sscanf(line, "w %d", &x) == 1) for (int i = 0; i < x; i += 10) { ms += 10; os_run(20000); }
    else if (sscanf(line, "s %179s", arg) == 1) shot(arg);
    else if (*line == 'r') { os_stop_app(); settle(); printf("relaunch: %s\n", os.running ? "app did not quit" : "quit ok"); os_launch(n); }
    else if (*line == 'q') os_stop_app();
    settle();
  }
  if (os.fault) {
    printf("D"); for (int i = 0; i < 8; i++) printf(" %x", cpu.d[i]);
    printf("\nA"); for (int i = 0; i < 8; i++) printf(" %x", cpu.a[i]);
    printf("\nreturn addresses:"); uint32_t fp = cpu.a[6];
    for (int i = 0; i < 8 && fp >= RAM_BASE && fp < RAM_BASE + RAM_SIZE - 8; i++) { printf(" %x", mem_r32(fp + 4) - PRC_BASE); fp = mem_r32(fp); }
    puts(""); shot("fault.pgm");
  }
  if (os.fault) printf("FAULT %s: %x at pc %x (code+%x)\n", os.fault, os.fault_info, os.fault_pc, os.fault_pc - prc_find('code', 1, 0));
  printf("%s, %u heap bytes free\n", os.running ? os.waiting ? "waiting for input" : "busy" : "ended", heap_free_bytes(0));
  return os.fault != 0;
}
