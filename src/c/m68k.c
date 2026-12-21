#include "m68k.h"

M68k cpu;

#define D cpu.d
#define A cpu.a
#define PC cpu.pc

typedef uint32_t u32;
typedef int32_t s32;

static const u32 MASK[3] = {0xFF, 0xFFFF, 0xFFFFFFFF};
static const u32 MSB[3] = {0x80, 0x8000, 0x80000000};

uint8_t m68k_ccr(void) {
  return cpu.x << 4 | cpu.n << 3 | cpu.z << 2 | cpu.v << 1 | cpu.c;
}
void m68k_set_ccr(uint8_t r) {
  cpu.x = r >> 4 & 1; cpu.n = r >> 3 & 1; cpu.z = r >> 2 & 1;
  cpu.v = r >> 1 & 1; cpu.c = r & 1;
}

static inline u32 fetch16(void) { u32 v = mem_r16(PC); PC += 2; return v; }
static inline u32 fetch32(void) { u32 v = mem_r32(PC); PC += 4; return v; }
static inline s32 sx8(u32 v) { return (int8_t)v; }
static inline s32 sx16(u32 v) { return (int16_t)v; }
static inline s32 sext(u32 v, int sz) { return sz == 0 ? sx8(v) : sz == 1 ? sx16(v) : (s32)v; }

static u32 rd(u32 a, int sz) { return sz == 0 ? mem_r8(a) : sz == 1 ? mem_r16(a) : mem_r32(a); }
static void wr(u32 a, u32 v, int sz) {
  if (sz == 0) mem_w8(a, v); else if (sz == 1) mem_w16(a, v); else mem_w32(a, v);
}

static void illegal(u32 op) { PC -= 2; cpu.stop = 1; cpu_fault("illegal opcode", op); }

// ---- effective addresses ----
static u32 indexed(u32 base) {
  u32 e = fetch16();
  u32 r = e & 0x8000 ? A[e >> 12 & 7] : D[e >> 12 & 7];
  if (!(e & 0x800)) r = sx16(r);
  return base + sx8(e) + r;
}

static u32 ea_addr(int mode, int reg, int sz) {
  u32 step = 1u << sz, a;
  switch (mode) {
    case 2: return A[reg];
    case 3: if (reg == 7 && !sz) step = 2; a = A[reg]; A[reg] += step; return a;
    case 4: if (reg == 7 && !sz) step = 2; return A[reg] -= step;
    case 5: a = A[reg]; return a + sx16(fetch16());
    case 6: return indexed(A[reg]);
    case 7:
      switch (reg) {
        case 0: return sx16(fetch16());
        case 1: return fetch32();
        case 2: a = PC; return a + sx16(fetch16());
        case 3: return indexed(PC);
      }
  }
  cpu.stop = 1; cpu_fault("bad address mode", mode << 3 | reg);
  return 0;
}

static u32 ea_read(int mode, int reg, int sz) {
  if (mode == 0) return D[reg] & MASK[sz];
  if (mode == 1) return A[reg] & MASK[sz];
  if (mode == 7 && reg == 4) return sz == 2 ? fetch32() : fetch16() & MASK[sz];
  return rd(ea_addr(mode, reg, sz), sz);
}

static inline void set_d(int r, u32 v, int sz) { D[r] = (D[r] & ~MASK[sz]) | (v & MASK[sz]); }

// Read-modify-write destination: address computed once.
typedef struct { u32 addr; uint8_t reg, isreg; } Dst;
static u32 dst_open(Dst *t, int mode, int reg, int sz) {
  t->isreg = mode == 0; t->reg = reg;
  if (mode == 0) return D[reg] & MASK[sz];
  t->addr = ea_addr(mode, reg, sz);
  return rd(t->addr, sz);
}
static void dst_put(const Dst *t, u32 v, int sz) {
  if (t->isreg) set_d(t->reg, v, sz); else wr(t->addr, v, sz);
}

// ---- flags and arithmetic ----
static inline void logic(u32 r, int sz) {
  cpu.n = (r & MSB[sz]) != 0; cpu.z = (r & MASK[sz]) == 0; cpu.v = cpu.c = 0;
}
static u32 add_(u32 s, u32 d, u32 x, int sz) {
  u32 r = s + d + x, m = MSB[sz];
  cpu.v = ((s ^ r) & (d ^ r) & m) != 0;
  cpu.c = (((s & d) | (~r & (s | d))) & m) != 0;
  cpu.n = (r & m) != 0;
  return r & MASK[sz];
}
static u32 sub_(u32 s, u32 d, u32 x, int sz) {
  u32 r = d - s - x, m = MSB[sz];
  cpu.v = ((s ^ d) & (r ^ d) & m) != 0;
  cpu.c = (((s & ~d) | (r & (s | ~d))) & m) != 0;
  cpu.n = (r & m) != 0;
  return r & MASK[sz];
}
static u32 add(u32 s, u32 d, int sz) { u32 r = add_(s, d, 0, sz); cpu.z = !r; cpu.x = cpu.c; return r; }
static u32 sub(u32 s, u32 d, int sz) { u32 r = sub_(s, d, 0, sz); cpu.z = !r; cpu.x = cpu.c; return r; }
static void cmp(u32 s, u32 d, int sz) { cpu.z = !sub_(s, d, 0, sz); }
static u32 addx(u32 s, u32 d, int sz) { u32 r = add_(s, d, cpu.x, sz); if (r) cpu.z = 0; cpu.x = cpu.c; return r; }
static u32 subx(u32 s, u32 d, int sz) { u32 r = sub_(s, d, cpu.x, sz); if (r) cpu.z = 0; cpu.x = cpu.c; return r; }

static u32 abcd(u32 s, u32 d) {
  u32 lo = (s & 15) + (d & 15) + cpu.x, r = (s & 0xF0) + (d & 0xF0) + lo;
  if (lo > 9) r += 6;
  cpu.c = cpu.x = r > 0x9F; if (cpu.c) r += 0x60;
  r &= 0xFF; if (r) cpu.z = 0; cpu.n = r >> 7;
  return r;
}
static u32 sbcd(u32 s, u32 d) {
  s32 lo = (s32)(d & 15) - (s32)(s & 15) - cpu.x, r = (s32)(d & 0xF0) - (s32)(s & 0xF0) + lo;
  s32 raw = (s32)d - (s32)s - cpu.x;
  if (lo < 0) r -= 6;
  if (raw < 0) r -= 0x60;
  cpu.c = cpu.x = r < 0;
  r &= 0xFF; if (r) cpu.z = 0; cpu.n = r >> 7;
  return r;
}

static bool cond(int cc) {
  bool r;
  switch (cc >> 1) {
    case 0: r = true; break;
    case 1: r = !cpu.c && !cpu.z; break;
    case 2: r = !cpu.c; break;
    case 3: r = !cpu.z; break;
    case 4: r = !cpu.v; break;
    case 5: r = !cpu.n; break;
    case 6: r = cpu.n == cpu.v; break;
    default: r = !cpu.z && cpu.n == cpu.v; break;
  }
  return r != (cc & 1);
}

// type: 0 AS, 1 LS, 2 ROX, 3 RO
static u32 shift(u32 v, int cnt, int type, int left, int sz) {
  u32 m = MSB[sz], mask = MASK[sz];
  v &= mask; cpu.v = 0; cpu.c = type == 2 ? cpu.x : 0;
  while (cnt--) {
    u32 out;
    if (left) {
      out = (v & m) != 0;
      u32 in = type == 2 ? cpu.x : type == 3 ? out : 0, old = v;
      v = (v << 1 | in) & mask;
      if (type == 0 && ((old ^ v) & m)) cpu.v = 1;
    } else {
      out = v & 1;
      u32 in = type == 0 ? (v & m) != 0 : type == 2 ? cpu.x : type == 3 ? out : 0;
      v = v >> 1 | (in ? m : 0);
    }
    cpu.c = out;
    if (type != 3) cpu.x = out;
  }
  cpu.n = (v & m) != 0; cpu.z = v == 0;
  return v;
}

static inline void push32(u32 v) { A[7] -= 4; mem_w32(A[7], v); }
static inline u32 pop32(void) { u32 v = mem_r32(A[7]); A[7] += 4; return v; }

static void movem(u32 op, int mode, int reg) {
  u32 list = fetch16(), a;
  int sz = op & 0x40 ? 2 : 1, step = 1 << sz;
  if (op & 0x400) {  // memory to registers
    a = mode == 3 ? A[reg] : ea_addr(mode, reg, sz);
    for (int i = 0; i < 16; i++) if (list >> i & 1) {
      u32 v = sext(rd(a, sz), sz); a += step;
      if (i < 8) D[i] = v; else A[i - 8] = v;
    }
    if (mode == 3) A[reg] = a;
  } else if (mode == 4) {
    a = A[reg];
    for (int i = 0; i < 16; i++) if (list >> i & 1) {
      a -= step; wr(a, i < 8 ? A[7 - i] : D[15 - i], sz);
    }
    A[reg] = a;
  } else {
    a = ea_addr(mode, reg, sz);
    for (int i = 0; i < 16; i++) if (list >> i & 1) { wr(a, i < 8 ? D[i] : A[i - 8], sz); a += step; }
  }
}

static void bitop(int type, u32 bit, int mode, int reg) {
  if (mode == 0) {
    u32 b = 1u << (bit & 31);
    cpu.z = !(D[reg] & b);
    if (type == 1) D[reg] ^= b; else if (type == 2) D[reg] &= ~b; else if (type == 3) D[reg] |= b;
    return;
  }
  u32 b = 1u << (bit & 7);
  if (type == 0) { cpu.z = !(ea_read(mode, reg, 0) & b); return; }
  Dst t; u32 v = dst_open(&t, mode, reg, 0);
  cpu.z = !(v & b);
  dst_put(&t, type == 1 ? v ^ b : type == 2 ? v & ~b : v | b, 0);
}

static void group0(u32 op, int mode, int reg) {
  int r9 = op >> 9 & 7, sz = op >> 6 & 3;
  if (op & 0x100) {
    if (mode == 1) {  // MOVEP
      u32 a = A[reg] + sx16(fetch16());
      int n = op & 0x40 ? 4 : 2;
      if (op & 0x80) for (int i = 0; i < n; i++) mem_w8(a + i * 2, D[r9] >> (8 * (n - 1 - i)));
      else {
        u32 v = 0;
        for (int i = 0; i < n; i++) v = v << 8 | mem_r8(a + i * 2);
        set_d(r9, v, n == 4 ? 2 : 1);
      }
      return;
    }
    bitop(sz, D[r9], mode, reg);
    return;
  }
  if (r9 == 4) { u32 bit = fetch16(); bitop(sz, bit, mode, reg); return; }
  if (sz == 3 || r9 == 7) { illegal(op); return; }
  u32 imm = sz == 2 ? fetch32() : fetch16() & MASK[sz];
  if (mode == 7 && reg == 4) {  // to CCR
    if (sz) { illegal(op); return; }
    u32 c = m68k_ccr();
    m68k_set_ccr(r9 == 0 ? c | imm : r9 == 1 ? c & imm : c ^ imm);
    return;
  }
  if (r9 == 6) { cmp(imm, ea_read(mode, reg, sz), sz); return; }
  Dst t; u32 v = dst_open(&t, mode, reg, sz);
  switch (r9) {
    case 0: v |= imm; logic(v, sz); break;
    case 1: v &= imm; logic(v, sz); break;
    case 2: v = sub(imm, v, sz); break;
    case 3: v = add(imm, v, sz); break;
    case 5: v ^= imm; logic(v, sz); break;
  }
  dst_put(&t, v, sz);
}

static void group4(u32 op, int mode, int reg) {
  int sz = op >> 6 & 3, r9 = op >> 9 & 7;
  Dst t; u32 v;
  if ((op & 0x1C0) == 0x1C0) { A[r9] = ea_addr(mode, reg, 2); return; }  // LEA
  if ((op & 0x1C0) == 0x180) {                                            // CHK
    s32 lim = sx16(ea_read(mode, reg, 1)), x = sx16(D[r9]);
    if (x < 0 || x > lim) cpu_trap(-6);
    return;
  }
  switch (op >> 8 & 15) {
    case 0x0:
      if (sz == 3) { dst_open(&t, mode, reg, 1); dst_put(&t, m68k_ccr(), 1); return; }  // MOVE SR
      v = dst_open(&t, mode, reg, sz); v = subx(v, 0, sz); dst_put(&t, v, sz); return;
    case 0x2: dst_open(&t, mode, reg, sz); cpu.n = cpu.v = cpu.c = 0; cpu.z = 1; dst_put(&t, 0, sz); return;
    case 0x4:
      if (sz == 3) { m68k_set_ccr(ea_read(mode, reg, 1)); return; }
      v = dst_open(&t, mode, reg, sz); dst_put(&t, sub(v, 0, sz), sz); return;
    case 0x6:
      if (sz == 3) { m68k_set_ccr(ea_read(mode, reg, 1)); return; }  // MOVE to SR: flags only
      v = ~dst_open(&t, mode, reg, sz); logic(v, sz); dst_put(&t, v, sz); return;
    case 0x8:
      if (sz == 0) { v = dst_open(&t, mode, reg, 0); dst_put(&t, sbcd(v, 0), 0); return; }  // NBCD
      if (sz == 1) {
        if (mode == 0) { D[reg] = D[reg] >> 16 | D[reg] << 16; logic(D[reg], 2); }  // SWAP
        else { u32 a = ea_addr(mode, reg, 2); push32(a); }                           // PEA
        return;
      }
      if (mode == 0) {  // EXT
        if (sz == 2) { set_d(reg, sx8(D[reg]), 1); logic(D[reg], 1); }
        else { D[reg] = sx16(D[reg]); logic(D[reg], 2); }
        return;
      }
      movem(op, mode, reg); return;
    case 0xA:
      if (op == 0x4AFC) break;
      if (sz == 3) { v = dst_open(&t, mode, reg, 0); logic(v, 0); dst_put(&t, v | 0x80, 0); return; }  // TAS
      logic(ea_read(mode, reg, sz), sz); return;
    case 0xC: movem(op, mode, reg); return;
    case 0xE:
      if (sz == 2) { v = ea_addr(mode, reg, 2); push32(PC); PC = v; return; }  // JSR
      if (sz == 3) { PC = ea_addr(mode, reg, 2); return; }                      // JMP
      if (sz == 1) switch (op >> 3 & 7) {
        case 0: case 1: cpu_trap(op & 15); return;
        case 2: push32(A[reg]); A[reg] = A[7]; A[7] += sx16(fetch16()); return;     // LINK
        case 3: A[7] = A[reg]; v = pop32(); A[reg] = v; return;                       // UNLK
        case 6:
          switch (op & 7) {
            case 0: case 1: return;                                          // RESET, NOP
            case 5: PC = pop32(); return;                                    // RTS
            case 6: if (cpu.v) cpu_trap(-7); return;                         // TRAPV
            case 7: m68k_set_ccr(mem_r16(A[7])); A[7] += 2; PC = pop32(); return;  // RTR
          }
      }
  }
  illegal(op);
}

static void divide(u32 op, int r9, int mode, int reg) {
  u32 s = ea_read(mode, reg, 1), n = D[r9];
  cpu.c = 0;
  if (!s) { cpu_trap(-5); return; }
  if (op & 0x100) {
    s32 d = sx16(s);
    int64_t q = (int64_t)(s32)n / d;
    if (q > 32767 || q < -32768) { cpu.v = 1; return; }
    u32 rem = (u32)((s32)n - (s32)q * d);
    D[r9] = rem << 16 | (q & 0xFFFF); logic(q, 1);
  } else {
    u32 q = n / s;
    if (q > 0xFFFF) { cpu.v = 1; return; }
    D[r9] = (n % s) << 16 | q; logic(q, 1);
  }
}

static void step(void) {
  u32 op = fetch16(), v;
  int mode = op >> 3 & 7, reg = op & 7, r9 = op >> 9 & 7, sz = op >> 6 & 3;
  Dst t;
  switch (op >> 12) {
    case 0x0: group0(op, mode, reg); return;
    case 0x1: case 0x2: case 0x3: {  // MOVE
      sz = op >> 12 == 1 ? 0 : op >> 12 == 3 ? 1 : 2;
      v = ea_read(mode, reg, sz);
      int dm = op >> 6 & 7;
      if (dm == 1) { A[r9] = sext(v, sz); return; }
      if (dm == 0) set_d(r9, v, sz); else { u32 a = ea_addr(dm, r9, sz); wr(a, v, sz); }
      logic(v, sz);
      return;
    }
    case 0x4: group4(op, mode, reg); return;
    case 0x5:
      if (sz == 3) {
        bool c = cond(op >> 8 & 15);
        if (mode == 1) {  // DBcc
          u32 base = PC; s32 disp = sx16(fetch16());
          if (!c) { u32 n = (D[reg] - 1) & 0xFFFF; set_d(reg, n, 1); if (n != 0xFFFF) PC = base + disp; }
          return;
        }
        dst_open(&t, mode, reg, 0); dst_put(&t, c ? 0xFF : 0, 0);
        return;
      }
      v = r9 ? r9 : 8;
      if (mode == 1) { A[reg] += op & 0x100 ? -v : v; return; }
      { u32 d = dst_open(&t, mode, reg, sz); dst_put(&t, op & 0x100 ? sub(v, d, sz) : add(v, d, sz), sz); }
      return;
    case 0x6: {
      u32 base = PC; s32 disp = sx8(op);
      if (!disp) disp = sx16(fetch16());
      int cc = op >> 8 & 15;
      if (cc == 1) { push32(PC); PC = base + disp; }
      else if (cond(cc)) PC = base + disp;
      return;
    }
    case 0x7: if (op & 0x100) break; D[r9] = sx8(op); logic(D[r9], 2); return;
    case 0x8: case 0xC: {
      bool is_and = op >> 12 == 0xC;
      if (sz == 3) {
        if (!is_and) { divide(op, r9, mode, reg); return; }
        v = ea_read(mode, reg, 1);
        D[r9] = op & 0x100 ? (u32)(sx16(v) * sx16(D[r9])) : v * (D[r9] & 0xFFFF);
        logic(D[r9], 2); return;
      }
      if ((op & 0x100) && mode < 2) {
        if (sz == 0) {  // ABCD / SBCD
          if (mode == 0) v = is_and ? abcd(D[reg] & 0xFF, D[r9] & 0xFF) : sbcd(D[reg] & 0xFF, D[r9] & 0xFF), set_d(r9, v, 0);
          else { u32 s = rd(ea_addr(4, reg, 0), 0), a = ea_addr(4, r9, 0), d = rd(a, 0); mem_w8(a, is_and ? abcd(s, d) : sbcd(s, d)); }
          return;
        }
        if (!is_and) break;
        if (sz == 1 && mode == 0) { v = D[r9]; D[r9] = D[reg]; D[reg] = v; return; }
        if (sz == 1) { v = A[r9]; A[r9] = A[reg]; A[reg] = v; return; }
        if (mode == 1) { v = D[r9]; D[r9] = A[reg]; A[reg] = v; return; }
        break;
      }
      if (op & 0x100) {
        v = dst_open(&t, mode, reg, sz); v = is_and ? v & D[r9] : v | D[r9];
        logic(v, sz); dst_put(&t, v, sz);
      } else {
        v = ea_read(mode, reg, sz); v = is_and ? v & D[r9] : v | D[r9];
        logic(v, sz); set_d(r9, v, sz);
      }
      return;
    }
    case 0x9: case 0xD: {
      bool is_add = op >> 12 == 0xD;
      if (sz == 3) {
        int s = op & 0x100 ? 2 : 1;
        v = sext(ea_read(mode, reg, s), s); A[r9] += is_add ? v : -v; return;
      }
      if ((op & 0x100) && mode < 2) {
        if (mode == 0) { u32 s = D[reg] & MASK[sz], d = D[r9] & MASK[sz]; set_d(r9, is_add ? addx(s, d, sz) : subx(s, d, sz), sz); }
        else { u32 s = rd(ea_addr(4, reg, sz), sz), a = ea_addr(4, r9, sz), d = rd(a, sz); wr(a, is_add ? addx(s, d, sz) : subx(s, d, sz), sz); }
        return;
      }
      if (op & 0x100) {
        v = dst_open(&t, mode, reg, sz); u32 s = D[r9] & MASK[sz];
        dst_put(&t, is_add ? add(s, v, sz) : sub(s, v, sz), sz);
      } else {
        v = ea_read(mode, reg, sz); u32 d = D[r9] & MASK[sz];
        set_d(r9, is_add ? add(v, d, sz) : sub(v, d, sz), sz);
      }
      return;
    }
    case 0xB:
      if (sz == 3) { int s = op & 0x100 ? 2 : 1; v = sext(ea_read(mode, reg, s), s); cmp(v, A[r9], 2); return; }
      if (!(op & 0x100)) { v = ea_read(mode, reg, sz); cmp(v, D[r9] & MASK[sz], sz); return; }
      if (mode == 1) { u32 s = rd(ea_addr(3, reg, sz), sz), d = rd(ea_addr(3, r9, sz), sz); cmp(s, d, sz); return; }
      v = dst_open(&t, mode, reg, sz) ^ (D[r9] & MASK[sz]); logic(v, sz); dst_put(&t, v, sz);
      return;
    case 0xE:
      if (sz == 3) {
        if (op & 0x800) break;
        v = dst_open(&t, mode, reg, 1);
        dst_put(&t, shift(v, 1, r9 & 3, op & 0x100, 1), 1);
        return;
      }
      { int cnt = op & 0x20 ? (int)(D[r9] & 63) : r9 ? r9 : 8;
        set_d(reg, shift(D[reg], cnt, op >> 3 & 3, op & 0x100, sz), sz); }
      return;
  }
  illegal(op);
}

int m68k_run(int budget) {
  int n = 0;
  cpu.stop = 0;
  while (n < budget && !cpu.stop) { step(); n++; }
  return n;
}
