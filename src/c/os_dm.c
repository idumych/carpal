// Storage: app preferences and small record databases, kept in watch storage as chunked blobs.
#include "os.h"
#include <string.h>

#define CHUNK 256
static uint32_t blob_key(const char *tag, uint32_t a, uint32_t b) {
  uint32_t h = 2166136261u;
  while (*tag) h = (h ^ (uint8_t)*tag++) * 16777619u;
  h = (h ^ a) * 16777619u; h = (h ^ (h >> 15) ^ b) * 16777619u;
  return (h ^ h >> 13) << 8;  // low byte numbers the chunks; chunk 0 is the header
}
// Header: length (4), caller's tag word (2). Written last, so an interrupted save keeps no half header.
static int blob_len(uint32_t key, uint16_t *tag) {
  uint8_t h[6]; if (plat_store_read(key, h, 6) != 6) return -1;
  if (tag) *tag = h[4] << 8 | h[5];
  return h[0] << 24 | h[1] << 16 | h[2] << 8 | h[3];
}
static bool blob_load(uint32_t key, uint32_t dst, uint32_t len) {
  uint8_t b[CHUNK];
  for (uint32_t o = 0, i = 1; o < len; o += CHUNK, i++) {
    int n = plat_store_read(key + i, b, CHUNK); if (n <= 0) return false;
    mem_write(dst + o, b, (uint32_t)n < len - o ? (uint32_t)n : len - o);
  }
  return true;
}
static bool blob_save(uint32_t key, uint16_t tag, uint32_t src, uint32_t len) {
  if (len > CHUNK * 200) return false;
  uint8_t b[CHUNK], old[CHUNK];
  for (uint32_t o = 0, i = 1; o < len; o += CHUNK, i++) {
    uint32_t n = len - o < CHUNK ? len - o : CHUNK; mem_read(src + o, b, n);
    if (plat_store_read(key + i, old, CHUNK) == (int)n && !memcmp(b, old, n)) continue;  // spare the flash
    if (!plat_store_write(key + i, b, n)) return false;
  }
  uint8_t h[6] = {len >> 24, len >> 16, len >> 8, len, tag >> 8, tag};
  return plat_store_write(key, h, 6);
}

int32_t pref_get(uint32_t creator, uint16_t id, uint32_t buf, uint32_t cap, uint16_t *version) {
  uint32_t key = blob_key("pref", creator, id); int n = blob_len(key, version);
  if (n < 0) return -1;
  if (buf && !blob_load(key, buf, (uint32_t)n < cap ? (uint32_t)n : cap)) return -1;
  return n;
}
bool pref_set(uint32_t creator, uint16_t id, uint16_t version, uint32_t buf, uint32_t n) { return blob_save(blob_key("pref", creator, id), version, buf, n); }

// ---- databases: LocalID = index + 1, open reference = 0xDB00 + index ----
#define MAX_DB 4
#define MAX_REC 8
#define ERR_FIND 0x0207
#define ERR_FULL 0x0202
#define ERR_INDEX 0x0206
#define ERR_EXISTS 0x0219
typedef struct { char name[32]; uint32_t type, creator; uint16_t attrs, count; } Db;
static Db s_db[MAX_DB];
static uint32_t s_rec[MAX_DB][MAX_REC]; static uint8_t s_open[MAX_DB]; static uint16_t s_err;
static uint32_t dir_key(int i) { return blob_key("dir", i, 0); }
static uint32_t rec_key(int i, int r) { return blob_key("rec", i, r); }

void dm_reset(void) {
  memset(s_db, 0, sizeof s_db); memset(s_rec, 0, sizeof s_rec); memset(s_open, 0, sizeof s_open); s_err = 0;
  for (int i = 0; i < MAX_DB; i++) if (plat_store_read(dir_key(i), &s_db[i], sizeof(Db)) != (int)sizeof(Db)) s_db[i].name[0] = 0;
}
static bool dir_save(int i) { return plat_store_write(dir_key(i), &s_db[i], sizeof(Db)); }
static int db_of(uint32_t id) { return id >= 1 && id <= MAX_DB && s_db[id - 1].name[0] ? (int)id - 1 : -1; }
static int db_ref(uint32_t ref) { int i = ref - 0xDB00; if (i < 0 || i >= MAX_DB || !s_open[i]) { cpu_fault("bad database reference", ref); return -1; } return i; }
static bool db_flush(int i, int r) {
  uint32_t p = handle_ptr(s_rec[i][r]);
  if (!blob_save(rec_key(i, r), 0, p, ptr_size(p))) { os.storage_full = true; return false; }
  return true;
}
static uint32_t db_open(int i) {
  if (i < 0) { s_err = ERR_FIND; return 0; }
  if (!s_open[i]) for (int r = 0; r < s_db[i].count; r++) {
    int n = blob_len(rec_key(i, r), NULL); uint32_t h = n < 0 ? 0 : handle_new(n);
    if (h && !blob_load(rec_key(i, r), handle_ptr(h), n)) { handle_free(h); h = 0; }
    s_rec[i][r] = h;
  }
  s_open[i]++; return 0xDB00 + i;
}

bool dm_trap(uint16_t t) {
  uint32_t p, q; int i, n;
  switch (t) {
    case 0xA041: {                                                                       // DmCreateDatabase
      char name[32]; a16(); mem_gets(a32(), name, 32); q = a32(); p = a32();
      for (i = 0; i < MAX_DB; i++) if (!strcmp(s_db[i].name, name)) { ret(s_err = ERR_EXISTS); return true; }
      for (i = 0; i < MAX_DB && s_db[i].name[0]; i++) {}
      if (i == MAX_DB) { ret(s_err = ERR_FULL); return true; }
      memset(&s_db[i], 0, sizeof(Db)); strcpy(s_db[i].name, name); s_db[i].creator = q; s_db[i].type = p;
      if (!dir_save(i)) { s_db[i].name[0] = 0; os.storage_full = true; ret(s_err = ERR_FULL); return true; }
      ret(0); break; }
    case 0xA042: a16(); i = db_of(a32()); if (i < 0) { ret(s_err = ERR_FIND); break; } s_db[i].name[0] = 0; dir_save(i); ret(0); break;
    case 0xA045: { char name[32]; a16(); mem_gets(a32(), name, 32);                      // DmFindDatabase
      for (i = 0; i < MAX_DB; i++) if (name[0] && !strcmp(s_db[i].name, name)) { ret(i + 1); return true; }
      s_err = ERR_FIND; ret(0); break; }
    case 0xA046: case 0xA047: a16(); i = db_of(a32()); if (i < 0) { ret(s_err = ERR_FIND); break; }  // DmDatabaseInfo, DmSetDatabaseInfo
      p = a32(); if (p && t == 0xA046) mem_write(p, s_db[i].name, 32);
      p = a32(); if (p) { if (t == 0xA046) mem_w16(p, s_db[i].attrs); else { n = mem_r16(p); if (n != s_db[i].attrs) { s_db[i].attrs = n; dir_save(i); } } }
      if (t == 0xA046) {
        p = a32(); if (p) mem_w16(p, 1);
        for (n = 0; n < 6; n++) { p = a32(); if (p) mem_w32(p, 0); }  // dates, modification number, app and sort info
        p = a32(); if (p) mem_w32(p, s_db[i].type);
        p = a32(); if (p) mem_w32(p, s_db[i].creator);
      }
      ret(0); break;
    case 0xA049: a16(); ret(db_open(db_of(a32()))); break;                               // DmOpenDatabase
    case 0xA075: q = a32(); p = a32(); for (i = 0; i < MAX_DB; i++) if (s_db[i].name[0] && s_db[i].type == q && s_db[i].creator == p) break;
      ret(db_open(i < MAX_DB ? i : -1)); break;
    case 0xA04A: i = db_ref(a32()); if (i < 0) break;                                    // DmCloseDatabase
      if (!--s_open[i]) for (n = 0; n < s_db[i].count; n++) if (s_rec[i][n]) { db_flush(i, n); handle_free(s_rec[i][n]); s_rec[i][n] = 0; }
      ret(0); break;
    case 0xA04C: i = db_ref(a32()); if (i < 0) break; p = a32(); if (p) mem_w32(p, i + 1); // DmOpenDatabaseInfo
      p = a32(); if (p) mem_w16(p, s_open[i]);
      p = a32(); if (p) mem_w16(p, 3);
      p = a32(); if (p) mem_w16(p, 0);
      p = a32(); if (p) mem_w8(p, 0);
      ret(0); break;
    case 0xA04E: ret(s_err); break;                                                      // DmGetLastErr
    case 0xA04F: i = db_ref(a32()); if (i >= 0) ret(s_db[i].count); break;               // DmNumRecords
    case 0xA055: { i = db_ref(a32()); if (i < 0) break; p = a32(); q = a32();            // DmNewRecord
      int c = s_db[i].count, at = p ? mem_r16(p) : c; if (at > c) at = c;
      uint32_t h = c < MAX_REC ? handle_new(q) : 0; if (!h) { s_err = ERR_FULL; ret(0); break; }
      for (n = c; n > at; n--) s_rec[i][n] = s_rec[i][n - 1];
      s_rec[i][at] = h; s_db[i].count++; dir_save(i); if (p) mem_w16(p, at);
      ret(h); break; }
    case 0xA056: case 0xA057: i = db_ref(a32()); if (i < 0) break; n = a16();            // DmRemoveRecord, DmDeleteRecord
      if (n >= s_db[i].count) { ret(s_err = ERR_INDEX); break; }
      if (s_rec[i][n]) handle_free(s_rec[i][n]);
      for (s_db[i].count--; n < s_db[i].count; n++) s_rec[i][n] = s_rec[i][n + 1];
      s_rec[i][n] = 0; dir_save(i); ret(0); break;
    case 0xA05B: case 0xA05C: i = db_ref(a32()); if (i < 0) break; n = a16();            // DmQueryRecord, DmGetRecord
      if (n >= s_db[i].count || !s_rec[i][n]) { s_err = ERR_INDEX; ret(0); break; } ret(s_rec[i][n]); break;
    case 0xA05D: i = db_ref(a32()); if (i < 0) break; n = a16(); q = a32();              // DmResizeRecord
      ret(n < s_db[i].count && s_rec[i][n] && handle_resize(s_rec[i][n], q) ? s_rec[i][n] : 0); break;
    case 0xA05E: ret(0); break;                                                          // DmReleaseRecord: written on close
    case 0xA076: p = a32(); p += a32(); q = a32(); mem_copy(p, q, a32()); ret(0); break; // DmWrite
    case 0xA077: p = a32(); p += a32(); q = a32(); mem_copy(p, q, mem_strlen(q) + 1); ret(0); break;
    case 0xA07E: p = a32(); p += a32(); q = a32(); mem_fill(p, a8(), q); ret(0); break;  // DmSet
    case 0xA078: ret(s_err = ERR_FIND); break;                                           // DmGetNextDatabaseByTypeCreator
    default: return false;
  }
  return true;
}
