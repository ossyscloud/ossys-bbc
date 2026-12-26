/* The 6502's instructions, cycle by cycle (cpu6502.h). Included once by a file that defines, before including it:
 *   RD(a)        one read cycle at address a, giving the byte (the bus's own time advances by the cycle)
 *   WR(a, v)     one write cycle
 *   IRQ_LINE()   nonzero while the IRQ line is held low
 *   CPU_STEP     the name of the function to define: void CPU_STEP(cpu6502 *c), which runs one instruction (or the
 *                interrupt or reset sequence due before it)
 * NMI is an edge: the bus sets c->nmi_edge when the line falls.
 *
 * Interrupts are sampled at the start of every cycle (the state the chip latches in the cycle before), so that an
 * instruction takes one only if it was wanted at the start of its last cycle: CLI, SEI and PLP take effect for the
 * instruction after next, as on the chip, and a taken branch that crosses no page samples a cycle early.
 * The NMOS chip's undocumented opcodes do what the chip does; the unstable ones (SHA, SHX, SHY, TAS, ANE, LXA) as the
 * chip does when it is stable, ANE and LXA with the constant &EE.
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#include "cpu6502.h"

#define CPU_POLL() (c->ip_now = (uint8_t)(c->nmi_edge || (IRQ_LINE() && !(c->p & FLAG_I))))
#define CR(a) (CPU_POLL(), (uint8_t)RD((uint16_t)(a)))
#define CW(a, v) do { CPU_POLL(); WR((uint16_t)(a), (uint8_t)(v)); } while (0)
#define PUSH(v) do { CW(0x100 | c->s, (v)); c->s--; } while (0)
#define SETNZ(v) (c->p = (uint8_t)((c->p & ~(FLAG_N | FLAG_Z)) | ((v) & 0x80) | (((v) & 0xff) ? 0 : FLAG_Z)))

static inline void cpu_adc(cpu6502 *c, uint8_t v) {
  unsigned a = c->a, carry = c->p & FLAG_C;
  if ((c->p & FLAG_D) && c->variant == CPU_NMOS) {
    unsigned lo = (a & 0x0f) + (v & 0x0f) + carry;
    if (lo > 9) lo += 6;
    unsigned hi = (a >> 4) + (v >> 4) + (lo > 0x0f);
    uint8_t p = c->p & ~(FLAG_N | FLAG_Z | FLAG_V | FLAG_C);
    if (((a + v + carry) & 0xff) == 0) p |= FLAG_Z;
    if (hi & 8) p |= FLAG_N;
    if (~(a ^ v) & (a ^ (hi << 4)) & 0x80) p |= FLAG_V;
    if (hi > 9) hi += 6;
    if (hi > 15) p |= FLAG_C;
    c->a = (uint8_t)((hi << 4) | (lo & 0x0f));
    c->p = p;
    return;
  }
  if (c->p & FLAG_D) {
    /* (The CMOS chips: flags from the decimal result.) */
    unsigned lo = (a & 0x0f) + (v & 0x0f) + carry;
    unsigned bin = a + v + carry;
    if (lo > 9) lo += 6;
    unsigned r = (a & 0xf0) + (v & 0xf0) + lo;
    if (lo > 0x0f) r = (a & 0xf0) + (v & 0xf0) + 0x10 + (lo & 0x0f);
    uint8_t p = c->p & ~(FLAG_N | FLAG_Z | FLAG_V | FLAG_C);
    if (~(a ^ v) & (a ^ r) & 0x80) p |= FLAG_V;
    if (r > 0x9f) r += 0x60;
    if (r > 0xff) p |= FLAG_C;
    (void)bin;
    c->a = (uint8_t)r;
    c->p = p;
    SETNZ(c->a);
    return;
  }
  unsigned r = a + v + carry;
  uint8_t p = c->p & ~(FLAG_V | FLAG_C);
  if (~(a ^ v) & (a ^ r) & 0x80) p |= FLAG_V;
  if (r > 0xff) p |= FLAG_C;
  c->p = p;
  c->a = (uint8_t)r;
  SETNZ(c->a);
}

static inline void cpu_sbc(cpu6502 *c, uint8_t v) {
  unsigned a = c->a, borrow = !(c->p & FLAG_C);
  unsigned r = a - v - borrow;
  uint8_t p = c->p & ~(FLAG_N | FLAG_Z | FLAG_V | FLAG_C);
  if ((a ^ v) & (a ^ r) & 0x80) p |= FLAG_V;
  if (r < 0x100) p |= FLAG_C;
  if (!(c->p & FLAG_D)) {
    c->p = p;
    c->a = (uint8_t)r;
    SETNZ(c->a);
    return;
  }
  if (c->variant == CPU_NMOS) {
    /* The NMOS chip: the flags are the binary subtraction's, the result decimal. */
    int lo = (int)(a & 0x0f) - (int)(v & 0x0f) - (int)borrow;
    int hi = (int)(a >> 4) - (int)(v >> 4);
    if (lo & 0x10) { lo -= 6; hi--; }
    if (hi & 0x10) hi -= 6;
    c->p = p;
    if (!(r & 0xff)) c->p |= FLAG_Z;
    c->p |= r & 0x80;
    c->a = (uint8_t)((hi << 4) | (lo & 0x0f));
    return;
  }
  int lo = (int)(a & 0x0f) - (int)(v & 0x0f) - (int)borrow;
  int d = (int)a - (int)v - (int)borrow;
  if (d < 0) d -= 0x60;
  if (lo < 0) d -= 0x06;
  c->p = p;
  c->a = (uint8_t)d;
  SETNZ(c->a);
}

static inline void cpu_cmp(cpu6502 *c, uint8_t r, uint8_t v) {
  unsigned d = (unsigned)r - v;
  c->p = (uint8_t)((c->p & ~FLAG_C) | (r >= v ? FLAG_C : 0));
  SETNZ(d);
}
static inline uint8_t cpu_asl(cpu6502 *c, uint8_t v) { c->p = (uint8_t)((c->p & ~FLAG_C) | (v >> 7)); v = (uint8_t)(v << 1); SETNZ(v); return v; }
static inline uint8_t cpu_lsr(cpu6502 *c, uint8_t v) { c->p = (uint8_t)((c->p & ~FLAG_C) | (v & 1)); v >>= 1; SETNZ(v); return v; }
static inline uint8_t cpu_rol(cpu6502 *c, uint8_t v) { uint8_t r = (uint8_t)((v << 1) | (c->p & FLAG_C)); c->p = (uint8_t)((c->p & ~FLAG_C) | (v >> 7)); SETNZ(r); return r; }
static inline uint8_t cpu_ror(cpu6502 *c, uint8_t v) { uint8_t r = (uint8_t)((v >> 1) | ((c->p & FLAG_C) << 7)); c->p = (uint8_t)((c->p & ~FLAG_C) | (v & 1)); SETNZ(r); return r; }
static inline uint8_t cpu_dec(cpu6502 *c, uint8_t v) { v--; SETNZ(v); return v; }
static inline uint8_t cpu_inc(cpu6502 *c, uint8_t v) { v++; SETNZ(v); return v; }
static inline void cpu_bit(cpu6502 *c, uint8_t v) {
  c->p = (uint8_t)((c->p & ~(FLAG_N | FLAG_V | FLAG_Z)) | (v & 0xc0) | ((c->a & v) ? 0 : FLAG_Z));
}

/* The interrupt sequence (and BRK's, which has read its signature byte): pushes, the vector, I set. */
static inline void cpu_vector(cpu6502 *c, int brk) {
  PUSH(c->pc >> 8);
  PUSH(c->pc & 0xff);
  /* (An NMI that comes in by now takes the vector, from an IRQ's sequence or BRK's.) */
  uint16_t vec = 0xfffe;
  if (c->nmi_edge) { c->nmi_edge = 0; vec = 0xfffa; }
  PUSH((c->p | FLAG_U | (brk ? FLAG_B : 0)) & (brk ? 0xff : ~FLAG_B));
  c->p |= FLAG_I;
  if (c->variant != CPU_NMOS) c->p &= ~FLAG_D;
  uint16_t lo = CR(vec);
  c->pc = (uint16_t)(lo | (CR(vec + 1) << 8));
}

static void CPU_STEP(cpu6502 *c) {
  uint16_t ea;
  uint8_t v, op;
  if (c->reset) {
    c->reset = 0; c->jammed = 0; c->nmi_edge = 0;
    CR(c->pc); CR(c->pc);
    CR(0x100 | c->s); c->s--; CR(0x100 | c->s); c->s--; CR(0x100 | c->s); c->s--;
    c->p |= FLAG_I | FLAG_U;
    if (c->variant != CPU_NMOS) c->p &= ~FLAG_D;
    uint16_t lo = CR(0xfffc);
    c->pc = (uint16_t)(lo | (CR(0xfffd) << 8));
    c->ip_now = 0;
    return;
  }
  if (c->jammed) { CR(0xffff); return; }
  if (c->ip_now) {
    CR(c->pc); CR(c->pc);
    cpu_vector(c, 0);
    c->ip_now = 0;
    return;
  }
  c->instructions++;
  op = CR(c->pc); c->pc++;

/* Addressing, each step one cycle. */
#define IMM() (CR(c->pc++))
#define EA_ZP() (ea = CR(c->pc++))
#define EA_ZPI(i) do { ea = CR(c->pc++); CR(ea); ea = (uint8_t)(ea + (i)); } while (0)
#define EA_ABS() do { ea = CR(c->pc++); ea |= (uint16_t)(CR(c->pc++) << 8); } while (0)
#define EA_ABSI_R(i) do { uint16_t b_ = CR(c->pc++); b_ |= (uint16_t)(CR(c->pc++) << 8); ea = (uint16_t)(b_ + (i)); \
    if ((ea ^ b_) & 0xff00) CR((b_ & 0xff00) | (ea & 0xff)); } while (0)
#define EA_ABSI_W(i) do { uint16_t b_ = CR(c->pc++); b_ |= (uint16_t)(CR(c->pc++) << 8); ea = (uint16_t)(b_ + (i)); \
    CR((b_ & 0xff00) | (ea & 0xff)); } while (0)
#define EA_IZX() do { uint8_t p_ = CR(c->pc++); CR(p_); p_ = (uint8_t)(p_ + c->x); ea = CR(p_); p_++; ea |= (uint16_t)(CR(p_) << 8); } while (0)
#define EA_IZY_R() do { uint8_t p_ = CR(c->pc++); uint16_t b_ = CR(p_); p_++; b_ |= (uint16_t)(CR(p_) << 8); ea = (uint16_t)(b_ + c->y); \
    if ((ea ^ b_) & 0xff00) CR((b_ & 0xff00) | (ea & 0xff)); } while (0)
#define EA_IZY_W() do { uint8_t p_ = CR(c->pc++); uint16_t b_ = CR(p_); p_++; b_ |= (uint16_t)(CR(p_) << 8); ea = (uint16_t)(b_ + c->y); \
    CR((b_ & 0xff00) | (ea & 0xff)); } while (0)
/* Read-modify-write on the NMOS chip: read, write the old value back, write the new. */
#define RMW(expr) do { v = CR(ea); CW(ea, v); v = (expr); CW(ea, v); } while (0)
#define BRANCH(cond) do { int8_t o_ = (int8_t)CR(c->pc++); if (cond) { uint16_t t_ = (uint16_t)(c->pc + o_); \
    if ((t_ ^ c->pc) & 0xff00) { CR(c->pc); CR((c->pc & 0xff00) | (t_ & 0xff)); } else { (void)RD(c->pc); } c->pc = t_; } } while (0)
/* The unstable stores: the value is ANDed with the base address's high byte plus one; where the index crosses a page,
 * the address's high byte becomes the value stored. */
#define UNSTABLE_STORE(r, idx, izy) do { uint16_t b_; if (izy) { uint8_t p_ = CR(c->pc++); b_ = CR(p_); p_++; b_ |= (uint16_t)(CR(p_) << 8); } \
    else { b_ = CR(c->pc++); b_ |= (uint16_t)(CR(c->pc++) << 8); } ea = (uint16_t)(b_ + (idx)); CR((b_ & 0xff00) | (ea & 0xff)); \
    uint8_t s_ = (uint8_t)((r) & ((b_ >> 8) + 1)); if ((ea ^ b_) & 0xff00) ea = (uint16_t)((s_ << 8) | (ea & 0xff)); CW(ea, s_); } while (0)

  switch (op) {
  /* ORA, AND, EOR, ADC, LDA, CMP, SBC: the eight addressing modes */
#define ALU(base, OP) \
  case base + 0x01: EA_IZX(); v = CR(ea); OP; break; \
  case base + 0x05: EA_ZP(); v = CR(ea); OP; break; \
  case base + 0x09: v = IMM(); OP; break; \
  case base + 0x0d: EA_ABS(); v = CR(ea); OP; break; \
  case base + 0x11: EA_IZY_R(); v = CR(ea); OP; break; \
  case base + 0x15: EA_ZPI(c->x); v = CR(ea); OP; break; \
  case base + 0x19: EA_ABSI_R(c->y); v = CR(ea); OP; break; \
  case base + 0x1d: EA_ABSI_R(c->x); v = CR(ea); OP; break;
  ALU(0x00, (c->a |= v, SETNZ(c->a)))
  ALU(0x20, (c->a &= v, SETNZ(c->a)))
  ALU(0x40, (c->a ^= v, SETNZ(c->a)))
  ALU(0x60, cpu_adc(c, v))
  ALU(0xa0, (c->a = v, SETNZ(c->a)))
  ALU(0xc0, cpu_cmp(c, c->a, v))
  ALU(0xe0, cpu_sbc(c, v))
#undef ALU
  /* STA */
  case 0x81: EA_IZX(); CW(ea, c->a); break;
  case 0x85: EA_ZP(); CW(ea, c->a); break;
  case 0x8d: EA_ABS(); CW(ea, c->a); break;
  case 0x91: EA_IZY_W(); CW(ea, c->a); break;
  case 0x95: EA_ZPI(c->x); CW(ea, c->a); break;
  case 0x99: EA_ABSI_W(c->y); CW(ea, c->a); break;
  case 0x9d: EA_ABSI_W(c->x); CW(ea, c->a); break;
  /* ASL, ROL, LSR, ROR, DEC, INC */
#define SHIFT(base, F) \
  case base + 0x06: EA_ZP(); RMW(F); break; \
  case base + 0x0e: EA_ABS(); RMW(F); break; \
  case base + 0x16: EA_ZPI(c->x); RMW(F); break; \
  case base + 0x1e: EA_ABSI_W(c->x); RMW(F); break;
  SHIFT(0x00, cpu_asl(c, v))
  SHIFT(0x20, cpu_rol(c, v))
  SHIFT(0x40, cpu_lsr(c, v))
  SHIFT(0x60, cpu_ror(c, v))
  SHIFT(0xc0, cpu_dec(c, v))
  SHIFT(0xe0, cpu_inc(c, v))
#undef SHIFT
  case 0x0a: CR(c->pc); c->a = cpu_asl(c, c->a); break;
  case 0x2a: CR(c->pc); c->a = cpu_rol(c, c->a); break;
  case 0x4a: CR(c->pc); c->a = cpu_lsr(c, c->a); break;
  case 0x6a: CR(c->pc); c->a = cpu_ror(c, c->a); break;
  /* The undocumented read-modify-write-and-operate group: SLO, RLA, SRE, RRA, DCP, ISC */
#define COMBO(base, F, OP) \
  case base + 0x03: EA_IZX(); RMW(F); OP; break; \
  case base + 0x07: EA_ZP(); RMW(F); OP; break; \
  case base + 0x0f: EA_ABS(); RMW(F); OP; break; \
  case base + 0x13: EA_IZY_W(); RMW(F); OP; break; \
  case base + 0x17: EA_ZPI(c->x); RMW(F); OP; break; \
  case base + 0x1b: EA_ABSI_W(c->y); RMW(F); OP; break; \
  case base + 0x1f: EA_ABSI_W(c->x); RMW(F); OP; break;
  COMBO(0x00, cpu_asl(c, v), (c->a |= v, SETNZ(c->a)))
  COMBO(0x20, cpu_rol(c, v), (c->a &= v, SETNZ(c->a)))
  COMBO(0x40, cpu_lsr(c, v), (c->a ^= v, SETNZ(c->a)))
  COMBO(0x60, cpu_ror(c, v), cpu_adc(c, v))
  COMBO(0xc0, (uint8_t)(v - 1), cpu_cmp(c, c->a, v))
  COMBO(0xe0, (uint8_t)(v + 1), cpu_sbc(c, v))
#undef COMBO
  /* SAX, LAX */
  case 0x83: EA_IZX(); CW(ea, c->a & c->x); break;
  case 0x87: EA_ZP(); CW(ea, c->a & c->x); break;
  case 0x8f: EA_ABS(); CW(ea, c->a & c->x); break;
  case 0x97: EA_ZPI(c->y); CW(ea, c->a & c->x); break;
  case 0xa3: EA_IZX(); c->a = c->x = CR(ea); SETNZ(c->a); break;
  case 0xa7: EA_ZP(); c->a = c->x = CR(ea); SETNZ(c->a); break;
  case 0xaf: EA_ABS(); c->a = c->x = CR(ea); SETNZ(c->a); break;
  case 0xb3: EA_IZY_R(); c->a = c->x = CR(ea); SETNZ(c->a); break;
  case 0xb7: EA_ZPI(c->y); c->a = c->x = CR(ea); SETNZ(c->a); break;
  case 0xbf: EA_ABSI_R(c->y); c->a = c->x = CR(ea); SETNZ(c->a); break;
  /* The undocumented immediates */
  case 0x0b: case 0x2b: c->a &= IMM(); SETNZ(c->a); c->p = (uint8_t)((c->p & ~FLAG_C) | (c->a >> 7)); break;   /* ANC */
  case 0x4b: c->a &= IMM(); c->a = cpu_lsr(c, c->a); break;                                                   /* ALR */
  case 0x6b: {                                                                                                  /* ARR */
    uint8_t t = c->a & IMM();
    uint8_t r = (uint8_t)((t >> 1) | ((c->p & FLAG_C) << 7));
    if (!(c->p & FLAG_D)) {
      c->a = r; SETNZ(r);
      c->p = (uint8_t)((c->p & ~(FLAG_C | FLAG_V)) | ((r >> 6) & 1) | (((r >> 6) ^ (r >> 5)) & 1 ? FLAG_V : 0));
    } else {
      SETNZ(r);
      c->p = (uint8_t)((c->p & ~FLAG_V) | ((t ^ r) & 0x40));
      if ((t & 0x0f) + (t & 0x01) > 5) r = (uint8_t)((r & 0xf0) | ((r + 6) & 0x0f));
      if ((t & 0xf0) + (t & 0x10) > 0x50) { c->p |= FLAG_C; r = (uint8_t)(r + 0x60); } else c->p &= ~FLAG_C;
      c->a = r;
    }
    break;
  }
  case 0xcb: { uint8_t m = IMM(); unsigned t = (unsigned)(c->a & c->x); c->x = (uint8_t)(t - m);                 /* SBX */
    c->p = (uint8_t)((c->p & ~FLAG_C) | (t >= m ? FLAG_C : 0)); SETNZ(c->x); break; }
  case 0xeb: cpu_sbc(c, IMM()); break;
  case 0x8b: v = IMM(); c->a = (uint8_t)((c->a | 0xee) & c->x & v); SETNZ(c->a); break;                        /* ANE */
  case 0xab: v = IMM(); c->a = c->x = (uint8_t)((c->a | 0xee) & v); SETNZ(c->a); break;                        /* LXA */
  case 0xbb: EA_ABSI_R(c->y); v = CR(ea) & c->s; c->a = c->x = c->s = v; SETNZ(v); break;                       /* LAS */
  case 0x93: UNSTABLE_STORE(c->a & c->x, c->y, 1); break;                                                       /* SHA */
  case 0x9f: UNSTABLE_STORE(c->a & c->x, c->y, 0); break;
  case 0x9e: UNSTABLE_STORE(c->x, c->y, 0); break;                                                              /* SHX */
  case 0x9c: UNSTABLE_STORE(c->y, c->x, 0); break;                                                              /* SHY */
  case 0x9b: c->s = c->a & c->x; UNSTABLE_STORE(c->s, c->y, 0); break;                                          /* TAS */
  /* NOPs of the undocumented kinds */
  case 0x1a: case 0x3a: case 0x5a: case 0x7a: case 0xda: case 0xfa: case 0xea: CR(c->pc); break;
  case 0x80: case 0x82: case 0x89: case 0xc2: case 0xe2: IMM(); break;
  case 0x04: case 0x44: case 0x64: EA_ZP(); CR(ea); break;
  case 0x14: case 0x34: case 0x54: case 0x74: case 0xd4: case 0xf4: EA_ZPI(c->x); CR(ea); break;
  case 0x0c: EA_ABS(); CR(ea); break;
  case 0x1c: case 0x3c: case 0x5c: case 0x7c: case 0xdc: case 0xfc: EA_ABSI_R(c->x); CR(ea); break;
  /* KIL: the chip stops, its bus left reading */
  case 0x02: case 0x12: case 0x22: case 0x32: case 0x42: case 0x52: case 0x62: case 0x72: case 0x92: case 0xb2: case 0xd2: case 0xf2:
    CR(c->pc); CR(0xffff); CR(0xfffe); CR(0xfffe);
    for (int i_ = 0; i_ < 6; i_++) CR(0xffff);
    c->jammed = 1; break;
  /* Loads and stores of X and Y, compares, BIT */
  case 0xa2: c->x = IMM(); SETNZ(c->x); break;
  case 0xa6: EA_ZP(); c->x = CR(ea); SETNZ(c->x); break;
  case 0xae: EA_ABS(); c->x = CR(ea); SETNZ(c->x); break;
  case 0xb6: EA_ZPI(c->y); c->x = CR(ea); SETNZ(c->x); break;
  case 0xbe: EA_ABSI_R(c->y); c->x = CR(ea); SETNZ(c->x); break;
  case 0xa0: c->y = IMM(); SETNZ(c->y); break;
  case 0xa4: EA_ZP(); c->y = CR(ea); SETNZ(c->y); break;
  case 0xac: EA_ABS(); c->y = CR(ea); SETNZ(c->y); break;
  case 0xb4: EA_ZPI(c->x); c->y = CR(ea); SETNZ(c->y); break;
  case 0xbc: EA_ABSI_R(c->x); c->y = CR(ea); SETNZ(c->y); break;
  case 0x86: EA_ZP(); CW(ea, c->x); break;
  case 0x8e: EA_ABS(); CW(ea, c->x); break;
  case 0x96: EA_ZPI(c->y); CW(ea, c->x); break;
  case 0x84: EA_ZP(); CW(ea, c->y); break;
  case 0x8c: EA_ABS(); CW(ea, c->y); break;
  case 0x94: EA_ZPI(c->x); CW(ea, c->y); break;
  case 0xe0: cpu_cmp(c, c->x, IMM()); break;
  case 0xe4: EA_ZP(); cpu_cmp(c, c->x, CR(ea)); break;
  case 0xec: EA_ABS(); cpu_cmp(c, c->x, CR(ea)); break;
  case 0xc0: cpu_cmp(c, c->y, IMM()); break;
  case 0xc4: EA_ZP(); cpu_cmp(c, c->y, CR(ea)); break;
  case 0xcc: EA_ABS(); cpu_cmp(c, c->y, CR(ea)); break;
  case 0x24: EA_ZP(); cpu_bit(c, CR(ea)); break;
  case 0x2c: EA_ABS(); cpu_bit(c, CR(ea)); break;
  /* Register operations */
  case 0xaa: CR(c->pc); c->x = c->a; SETNZ(c->x); break;
  case 0xa8: CR(c->pc); c->y = c->a; SETNZ(c->y); break;
  case 0x8a: CR(c->pc); c->a = c->x; SETNZ(c->a); break;
  case 0x98: CR(c->pc); c->a = c->y; SETNZ(c->a); break;
  case 0xba: CR(c->pc); c->x = c->s; SETNZ(c->x); break;
  case 0x9a: CR(c->pc); c->s = c->x; break;
  case 0xe8: CR(c->pc); c->x++; SETNZ(c->x); break;
  case 0xc8: CR(c->pc); c->y++; SETNZ(c->y); break;
  case 0xca: CR(c->pc); c->x--; SETNZ(c->x); break;
  case 0x88: CR(c->pc); c->y--; SETNZ(c->y); break;
  case 0x18: CR(c->pc); c->p &= ~FLAG_C; break;
  case 0x38: CR(c->pc); c->p |= FLAG_C; break;
  case 0x58: CR(c->pc); c->p &= ~FLAG_I; break;
  case 0x78: CR(c->pc); c->p |= FLAG_I; break;
  case 0xb8: CR(c->pc); c->p &= ~FLAG_V; break;
  case 0xd8: CR(c->pc); c->p &= ~FLAG_D; break;
  case 0xf8: CR(c->pc); c->p |= FLAG_D; break;
  /* Branches */
  case 0x10: BRANCH(!(c->p & FLAG_N)); break;
  case 0x30: BRANCH(c->p & FLAG_N); break;
  case 0x50: BRANCH(!(c->p & FLAG_V)); break;
  case 0x70: BRANCH(c->p & FLAG_V); break;
  case 0x90: BRANCH(!(c->p & FLAG_C)); break;
  case 0xb0: BRANCH(c->p & FLAG_C); break;
  case 0xd0: BRANCH(!(c->p & FLAG_Z)); break;
  case 0xf0: BRANCH(c->p & FLAG_Z); break;
  /* Jumps, the stack */
  case 0x4c: EA_ABS(); c->pc = ea; break;
  case 0x6c: { EA_ABS(); uint16_t lo = CR(ea); c->pc = (uint16_t)(lo | (CR((ea & 0xff00) | ((ea + 1) & 0xff)) << 8)); break; }
  case 0x20: { uint16_t lo = CR(c->pc++); CR(0x100 | c->s); PUSH(c->pc >> 8); PUSH(c->pc & 0xff);
    c->pc = (uint16_t)(lo | (CR(c->pc) << 8)); break; }
  case 0x60: { CR(c->pc); CR(0x100 | c->s); c->s++; uint16_t lo = CR(0x100 | c->s); c->s++;
    c->pc = (uint16_t)(lo | (CR(0x100 | c->s) << 8)); CR(c->pc); c->pc++; break; }
  case 0x40: { CR(c->pc); CR(0x100 | c->s); c->s++; c->p = (uint8_t)(CR(0x100 | c->s) | FLAG_U) & ~FLAG_B; c->s++;
    uint16_t lo = CR(0x100 | c->s); c->s++; c->pc = (uint16_t)(lo | (CR(0x100 | c->s) << 8)); break; }
  case 0x00: CR(c->pc); c->pc++; cpu_vector(c, 1); break;
  case 0x48: CR(c->pc); PUSH(c->a); break;
  case 0x08: CR(c->pc); PUSH(c->p | FLAG_B | FLAG_U); break;
  case 0x68: CR(c->pc); CR(0x100 | c->s); c->s++; c->a = CR(0x100 | c->s); SETNZ(c->a); break;
  case 0x28: CR(c->pc); CR(0x100 | c->s); c->s++; c->p = (uint8_t)(CR(0x100 | c->s) | FLAG_U) & ~FLAG_B; break;
  default: break;
  }
#undef IMM
#undef EA_ZP
#undef EA_ZPI
#undef EA_ABS
#undef EA_ABSI_R
#undef EA_ABSI_W
#undef EA_IZX
#undef EA_IZY_R
#undef EA_IZY_W
#undef RMW
#undef BRANCH
#undef UNSTABLE_STORE
}
