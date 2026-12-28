/* The 6502 translator: hot 6502 code turned into WebAssembly while it runs (jit.h; ADR 0157 in the base's docs).
 *
 * A block is a run of up to 48 instructions in a row, from an address the interpreter has started at HOT times: one
 * WebAssembly function, a loop round a switch on the instruction to start at, so that it can be entered at any of its
 * instructions and its own branches, jumps and subroutine calls that land inside it stay inside it. Every instruction
 * of a block has an entry in jit_map, which machine_run looks in before each instruction.
 *
 * What makes it exact. Before each instruction the block compares the cycles it has run, plus the most the instruction
 * can take, with its budget (the cycles to the machine's next event or the end of the run): unless the instruction is
 * sure to end before then the block returns and the interpreter runs it, cycle by cycle, with the event where it falls.
 * So translated code only ever runs between events, where the devices, the interrupt lines and the paged ROM cannot
 * change. It is entered only with no interrupt wanted, and leaves to the interpreter every instruction that could
 * change that (CLI, SEI, PLP, RTI, BRK), the undocumented ones, and any that reads or writes the I/O pages: one whose
 * address is in the instruction is not translated, and one whose address comes from a register or the zero page
 * leaves the block, before it has done anything, when the address turns out to be there. Cycles are counted as the
 * interpreter spends them, the extra one of a page crossed and of a branch taken included.
 *
 * Code that changes: a page of RAM that holds translated code is watched (jit_watch). A store there from the
 * interpreter or from a block drops the blocks whose instructions it touches (a store beside them, data in the same
 * page, drops nothing), and a block that stored so returns once the instruction is done, so that code which writes
 * its own next instruction runs what it wrote. A page that has lost blocks DROPS times is left to the interpreter.
 * Sideways RAM written drops its slot's blocks; a reset or a state loaded drops everything. Pages 0 and 1 are never
 * translated, so stores to the zero page and the stack need no look.
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#include "jit.h"
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

int jit_on;
uint32_t *jit_map[256];
uint8_t jit_watch[128];
int32_t jit_budget;
int jit_pending;

#ifndef __wasm__

void jit_configure(machine *m, int wanted) { (void)m; (void)wanted; }
void jit_cold(machine *m, uint16_t pc) { (void)m; (void)pc; }
void jit_ram_written(uint16_t a) { (void)a; }
void jit_slot_written(int slot) { (void)slot; }
void jit_paged(int slot) { (void)slot; }
void jit_flush(void) {}
void jit_reap(void) {}
void jit_report(FILE *f) { (void)f; }

#else

#include <ossys/code.h>

#define MAXN 48                 /* instructions a block */
#define NBLK 2048               /* blocks at once: beyond it, or CODE_MOST bytes of modules, everything is dropped */
#define CODE_MOST (4u << 20)
#define HOT 24                  /* starts by the interpreter before an address is translated */
#define DROPS 8                 /* blocks a page of RAM may lose to stores before it is left to the interpreter */

enum { K_NONE, ORA, AND, EOR, ADC, STA, LDA, CMP, SBC, ASL, ROL, LSR, ROR, DEC, INC, LDX, LDY, STX, STY, CPX, CPY, BIT,
       TAX, TAY, TXA, TYA, TSX, TXS, INX, INY, DEX, DEY, CLC, SEC, CLV, CLD, SED, NOP,
       BPL, BMI, BVC, BVS, BCC, BCS, BNE, BEQ, JMP, JMI, JSR, RTS, PHA, PHP, PLA };
enum { IMP, ACC, IMM, ZP, ZPX, ZPY, ABS, ABX, ABY, IZX, IZY, REL, IND };

typedef struct { uint16_t addr, arg; uint8_t kind, mode, len, cyc, cross, most; } Ins;
typedef struct { uint32_t start, end, bytes; int32_t fn; int8_t slot; uint8_t live, n; uint16_t at[MAXN]; } Blk;

static machine *mach;
static uint8_t kind_of[256], mode_of[256];
static Blk blk[NBLK];
static int nlive, off;
static uint32_t code_bytes;
static uint32_t *slotmap[16][64];
static int cur_slot, slot_live[16];
static uint8_t ram_code[0x8000];        /* how many blocks have an instruction's byte at each address of RAM */
static uint8_t drops[128], never_page[128];
static int32_t dead[2 * NBLK];        /* dropped, to be unloaded once no block is running (jit_reap) */
static int ndead;
static struct { unsigned long blocks, insns, bytes, dropped, flushes, refused; } st;

static void set(int op, int kind, int mode) { kind_of[op] = (uint8_t)kind; mode_of[op] = (uint8_t)mode; }

static void table(void) {
  static const uint8_t alu[8] = { ORA, AND, EOR, ADC, STA, LDA, CMP, SBC }, alu_mode[8] = { IZX, ZP, IMM, ABS, IZY, ZPX, ABY, ABX };
  static const uint8_t shift[8] = { ASL, ROL, LSR, ROR, 0, 0, DEC, INC };
  static const uint8_t rest[][3] = {
    { 0xa2, LDX, IMM }, { 0xa6, LDX, ZP }, { 0xb6, LDX, ZPY }, { 0xae, LDX, ABS }, { 0xbe, LDX, ABY },
    { 0xa0, LDY, IMM }, { 0xa4, LDY, ZP }, { 0xb4, LDY, ZPX }, { 0xac, LDY, ABS }, { 0xbc, LDY, ABX },
    { 0x86, STX, ZP }, { 0x96, STX, ZPY }, { 0x8e, STX, ABS }, { 0x84, STY, ZP }, { 0x94, STY, ZPX }, { 0x8c, STY, ABS },
    { 0xe0, CPX, IMM }, { 0xe4, CPX, ZP }, { 0xec, CPX, ABS }, { 0xc0, CPY, IMM }, { 0xc4, CPY, ZP }, { 0xcc, CPY, ABS },
    { 0x24, BIT, ZP }, { 0x2c, BIT, ABS },
    { 0xaa, TAX, IMP }, { 0xa8, TAY, IMP }, { 0x8a, TXA, IMP }, { 0x98, TYA, IMP }, { 0xba, TSX, IMP }, { 0x9a, TXS, IMP },
    { 0xe8, INX, IMP }, { 0xc8, INY, IMP }, { 0xca, DEX, IMP }, { 0x88, DEY, IMP },
    { 0x18, CLC, IMP }, { 0x38, SEC, IMP }, { 0xb8, CLV, IMP }, { 0xd8, CLD, IMP }, { 0xf8, SED, IMP }, { 0xea, NOP, IMP },
    { 0x10, BPL, REL }, { 0x30, BMI, REL }, { 0x50, BVC, REL }, { 0x70, BVS, REL }, { 0x90, BCC, REL }, { 0xb0, BCS, REL },
    { 0xd0, BNE, REL }, { 0xf0, BEQ, REL },
    { 0x4c, JMP, ABS }, { 0x6c, JMI, IND }, { 0x20, JSR, ABS }, { 0x60, RTS, IMP }, { 0x48, PHA, IMP }, { 0x08, PHP, IMP }, { 0x68, PLA, IMP },
  };
  for (int a = 0; a < 8; a++) {
    for (int b = 0; b < 8; b++) if ((a << 5 | b << 2 | 1) != 0x89) set(a << 5 | b << 2 | 1, alu[a], alu_mode[b]);
    if (!shift[a]) continue;
    set(a << 5 | 0x06, shift[a], ZP); set(a << 5 | 0x0e, shift[a], ABS); set(a << 5 | 0x16, shift[a], ZPX); set(a << 5 | 0x1e, shift[a], ABX);
    if (a < 4) set(a << 5 | 0x0a, shift[a], ACC);
  }
  for (size_t i = 0; i < sizeof rest / sizeof rest[0]; i++) set(rest[i][0], rest[i][1], rest[i][2]);
}

static int is_store(int k) { return k == STA || k == STX || k == STY; }
static int is_shift(int k) { return k >= ASL && k <= INC; }
static int is_branch(int k) { return k >= BPL && k <= BEQ; }

/* An instruction's cycles as the interpreter spends them (cpu6502_exec.h), and whether a page crossed adds one. */
static int cycles(int kind, int mode, int *cross) {
  *cross = 0;
  if (is_store(kind)) return mode == ZP ? 3 : mode == ZPX || mode == ZPY || mode == ABS ? 4 : mode == ABX || mode == ABY ? 5 : 6;
  if (is_shift(kind)) return mode == ACC ? 2 : mode == ZP ? 5 : mode == ZPX || mode == ABS ? 6 : 7;
  if (kind <= BIT) {
    *cross = mode == ABX || mode == ABY || mode == IZY;
    return mode == IMM ? 2 : mode == ZP ? 3 : mode == IZX ? 6 : mode == IZY ? 5 : 4;
  }
  return kind == JMP ? 3 : kind == JMI ? 5 : kind == JSR || kind == RTS ? 6 : kind == PHA || kind == PHP ? 3 : kind == PLA ? 4 : 2;
}

static uint32_t *page_for(int slot, uint32_t a, int make) {
  int paged = a >= 0x8000 && a < 0xc000;
  uint32_t **pp = paged ? &slotmap[slot][(a >> 8) - 0x80] : &jit_map[a >> 8];
  if (!*pp && make) {
    *pp = calloc(256, sizeof(uint32_t));
    if (paged && slot == cur_slot) jit_map[a >> 8] = *pp;
  }
  return *pp;
}

void jit_paged(int slot) {
  cur_slot = slot;
  for (int p = 0; p < 64; p++) jit_map[0x80 + p] = slotmap[slot][p];
}

/* The instructions from pc that make a block, and where it ends: 0 if the first cannot be translated. */
static int decode(machine *m, uint32_t pc, Ins *ins, uint32_t *end) {
  uint32_t hi = pc < 0x8000 ? 0x8000 : pc < 0xc000 ? 0xc000 : pc < 0xfc00 ? 0xfc00 : 0x10000, a = pc;
  int n = 0;
  if (pc < 0x200 || (pc >= 0xfc00 && pc < 0xff00)) return 0;
#define CODE(x) (m->rd_page[(x) >> 8][(x) & 0xff])
  while (n < MAXN && a < hi) {
    uint32_t *mp = jit_map[a >> 8];
    if (n && mp && (mp[a & 0xff] & JIT_HERE)) break;
    Ins *in = &ins[n];
    uint8_t op = CODE(a);
    int kind = kind_of[op], mode = mode_of[op];
    int len = mode == IMP || mode == ACC ? 1 : mode == ABS || mode == ABX || mode == ABY || mode == IND ? 3 : 2;
    if (!kind || a + (uint32_t)len > hi) break;
    if (a < 0x8000 && (never_page[a >> 8] || never_page[(a + (uint32_t)len - 1) >> 8])) break;
    uint32_t arg = len == 1 ? 0 : CODE(a + 1);
    if (len == 3) arg |= (uint32_t)CODE(a + 2) << 8;
    /* The I/O pages: an address there, or an index that could reach there (or, crossing a page, read there on the way). */
    if (mode == ABS && kind != JMP && kind != JSR && arg >= 0xfc00 && arg < 0xff00) break;
    if ((mode == ABX || mode == ABY) && arg > 0xfb00 && arg < 0xff00) break;
    if (mode == IND && arg >= 0xfc00 && arg < 0xff00) break;
    int cross;
    in->addr = (uint16_t)a; in->kind = (uint8_t)kind; in->mode = (uint8_t)mode; in->len = (uint8_t)len;
    in->cyc = (uint8_t)cycles(kind, mode, &cross);
    in->cross = (uint8_t)cross;
    in->most = (uint8_t)(in->cyc + cross);
    if (is_branch(kind)) {
      uint32_t next = a + 2, target = (next + (uint32_t)(int8_t)arg) & 0xffff;
      arg = target;
      in->cross = (uint8_t)(((next ^ target) & 0xff00) ? 2 : 1);     /* (here: what a branch taken adds) */
      in->most = (uint8_t)(2 + in->cross);
    }
    in->arg = (uint16_t)arg;
    n++; a += (uint32_t)len;
    if (kind == JMP || kind == JMI || kind == RTS) break;
  }
#undef CODE
  *end = a;
  return n;
}

/* ---- the WebAssembly written ---- */
typedef struct { uint8_t p[24 * 1024]; size_t n; int bad; } Buf;
static Buf code, body, sec, mod;
static Buf *c;

static void put(Buf *b, const void *d, size_t k) {
  if (b->n + k > sizeof b->p) { b->bad = 1; return; }
  memcpy(b->p + b->n, d, k); b->n += k;
}
static void byte_to(Buf *b, uint8_t x) { put(b, &x, 1); }
static void uleb_to(Buf *b, uint32_t x) { do { uint8_t y = x & 127; x >>= 7; byte_to(b, (uint8_t)(y | (x ? 128 : 0))); } while (x); }
static void name_to(Buf *b, const char *s) { uleb_to(b, (uint32_t)strlen(s)); put(b, s, strlen(s)); }
static void section(uint8_t id, Buf *from) { byte_to(&mod, id); uleb_to(&mod, (uint32_t)from->n); put(&mod, from->p, from->n); from->n = 0; }

enum { W_BLOCK = 0x02, W_LOOP = 0x03, W_IF = 0x04, W_ELSE = 0x05, W_END = 0x0b, W_BR = 0x0c, W_BRTABLE = 0x0e, W_CALL = 0x10,
       W_GET = 0x20, W_SET = 0x21, W_TEE = 0x22, W_LOAD = 0x28, W_LOAD64 = 0x29, W_LOAD8U = 0x2d, W_STORE64 = 0x37, W_STORE8 = 0x3a,
       W_STORE16 = 0x3b, W_CONST = 0x41, W_EQZ = 0x45, W_LTU = 0x49, W_GES = 0x4e, W_GEU = 0x4f, W_ADD = 0x6a, W_SUB = 0x6b, W_AND = 0x71,
       W_OR = 0x72, W_XOR = 0x73, W_SHL = 0x74, W_SHRU = 0x76, W_ADD64 = 0x7c, W_EXTU = 0xad, W_VOID = 0x40 };
/* The locals: the instruction to start at (the parameter), the registers, P's other bits (I, D, V and the unused
 * two), the last result (N and Z: Z is its low byte being 0, N its bit 7 or bit 8), carry, the cycles and instructions
 * run, the budget, and scratch. */
enum { L_E, L_A, L_X, L_Y, L_S, L_P, L_NZ, L_C, L_CYC, L_IC, L_B, L_EA, L_V, L_T, L_PC, NLOCAL };
enum { F_STORE, F_HIGH, F_ADC, F_SBC, NIMPORT };

static const Ins *bins;         /* the block being written */
static int bn, open_, ifd;      /* its length; the switch's blocks still open; the ifs open */
static uint32_t RAM, MOS, RDP, WATCH;

static void B(uint8_t x) { byte_to(c, x); }
static void U(uint32_t x) { uleb_to(c, x); }
static void K(int32_t v) {
  B(W_CONST);
  for (;;) { uint8_t y = (uint8_t)(v & 127); v >>= 7; if ((v == 0 && !(y & 64)) || (v == -1 && (y & 64))) { B(y); break; } B((uint8_t)(y | 128)); }
}
static void G(int l) { B(W_GET); U((uint32_t)l); }
static void SET(int l) { B(W_SET); U((uint32_t)l); }
static void TEE(int l) { B(W_TEE); U((uint32_t)l); }
static void M(uint8_t op, uint32_t at) { B(op); B(0); U(at); }
static void IF(void) { B(W_IF); B(W_VOID); ifd++; }
static void ELSE(void) { B(W_ELSE); }
static void END(void) { B(W_END); ifd--; }
static void CALL(int f) { B(W_CALL); U((uint32_t)f); }
static void KAND(int32_t k) { K(k); B(W_AND); }

/* Out of the block, to go on at pc; and on to target, inside the block if it is one of its instructions. */
static void leave(uint32_t pc) { K((int32_t)pc); SET(L_PC); B(W_BR); U((uint32_t)(ifd + open_ + 1)); }
static void go(uint32_t target) {
  for (int i = 0; i < bn; i++) if (bins[i].addr == target) { K(i); SET(L_E); B(W_BR); U((uint32_t)(ifd + open_)); return; }
  leave(target);
}

/* P whole, from its parts (on the stack); and the parts from L_P whole. */
static void pack(void) {
  G(L_P); KAND(0x7c); G(L_C); B(W_OR);
  G(L_NZ); KAND(0xff); B(W_EQZ); K(1); B(W_SHL); B(W_OR);
  G(L_NZ); K(1); B(W_SHRU); G(L_NZ); B(W_OR); KAND(0x80); B(W_OR);
}
static void unpack(void) {
  G(L_P); KAND(1); SET(L_C);
  G(L_P); KAND(0x80); K(1); B(W_SHL); G(L_P); K(1); B(W_SHRU); KAND(1); K(1); B(W_XOR); B(W_OR); SET(L_NZ);
}

/* The address an instruction works on, into L_EA where it is not in the instruction itself; the cycle a page crossed
 * costs a read; and the way out, before anything is done, where the address could be in the I/O pages. */
static void address(const Ins *in) {
  int r = in->mode == ZPX || in->mode == ABX ? L_X : L_Y;
  switch (in->mode) {
  case ZPX: case ZPY: K(in->arg); G(r); B(W_ADD); KAND(0xff); SET(L_EA); break;
  case ABX: case ABY:
    K(in->arg); G(r); B(W_ADD); KAND(0xffff); SET(L_EA);
    if (in->cross) { G(L_CYC); K(in->arg & 0xff); G(r); B(W_ADD); K(8); B(W_SHRU); B(W_ADD); SET(L_CYC); }
    break;
  case IZX:
    K(in->arg); G(L_X); B(W_ADD); KAND(0xff); SET(L_T);
    G(L_T); M(W_LOAD8U, RAM); G(L_T); K(1); B(W_ADD); KAND(0xff); M(W_LOAD8U, RAM); K(8); B(W_SHL); B(W_OR); SET(L_EA);
    G(L_EA); K(0xfc00); B(W_SUB); K(0x300); B(W_LTU); IF(); leave(in->addr); END();
    break;
  case IZY:
    K(0); M(W_LOAD8U, RAM + in->arg); K(0); M(W_LOAD8U, RAM + ((in->arg + 1u) & 0xff)); K(8); B(W_SHL); B(W_OR); SET(L_T);
    G(L_T); K(0xfb01); B(W_SUB); K(0x3ff); B(W_LTU); IF(); leave(in->addr); END();
    G(L_T); G(L_Y); B(W_ADD); KAND(0xffff); SET(L_EA);
    if (in->cross) { G(L_CYC); G(L_T); KAND(0xff); G(L_Y); B(W_ADD); K(8); B(W_SHRU); B(W_ADD); SET(L_CYC); }
    break;
  default: break;
  }
}

static void rd_at(uint32_t a) {
  if (a < 0x8000) { K(0); M(W_LOAD8U, RAM + a); }
  else if (a >= 0xc000) { K(0); M(W_LOAD8U, MOS + a - 0xc000); }
  else { K(0); M(W_LOAD, RDP + (a >> 8) * 4); M(W_LOAD8U, a & 0xff); }
}
/* The operand's byte, on the stack. */
static void rd(const Ins *in) {
  switch (in->mode) {
  case IMM: K(in->arg); break;
  case ZP: K(0); M(W_LOAD8U, RAM + in->arg); break;
  case ZPX: case ZPY: G(L_EA); M(W_LOAD8U, RAM); break;
  case ABS: rd_at(in->arg); break;
  default: G(L_EA); K(8); B(W_SHRU); K(2); B(W_SHL); M(W_LOAD, RDP); G(L_EA); KAND(0xff); B(W_ADD); M(W_LOAD8U, 0); break;
  }
}
/* The local v stored at the operand's address: the instruction's last act. */
static void wr(const Ins *in, int v) {
  uint32_t next = (uint32_t)in->addr + in->len, a = in->arg;
  switch (in->mode) {
  case ZP: K(0); G(v); M(W_STORE8, RAM + a); return;
  case ZPX: case ZPY: G(L_EA); G(v); M(W_STORE8, RAM); return;
  case ABS:
    if (a < 0x200) { K(0); G(v); M(W_STORE8, RAM + a); }
    else if (a < 0x8000) {
      K(0); M(W_LOAD8U, WATCH + (a >> 8)); IF();
      K((int32_t)a); G(v); CALL(F_STORE); IF(); leave(next); END();
      ELSE(); K(0); G(v); M(W_STORE8, RAM + a); END();
    } else if (a < 0xc000) { K((int32_t)a); G(v); CALL(F_HIGH); IF(); leave(next); END(); }
    return;
  default:
    G(L_EA); K(0x8000); B(W_LTU); IF();
    G(L_EA); K(8); B(W_SHRU); M(W_LOAD8U, WATCH); IF();
    G(L_EA); G(v); CALL(F_STORE); IF(); leave(next); END();
    ELSE(); G(L_EA); G(v); M(W_STORE8, RAM); END();
    ELSE(); G(L_EA); G(v); CALL(F_HIGH); IF(); leave(next); END(); END();
  }
}

static void push(void) { M(W_STORE8, RAM + 0x100); G(L_S); K(255); B(W_ADD); KAND(0xff); SET(L_S); }   /* (after G(L_S) and the byte) */
static void pull(void) { G(L_S); K(1); B(W_ADD); KAND(0xff); TEE(L_S); M(W_LOAD8U, RAM + 0x100); }

/* ADC of L_V into A (SBC likewise): in decimal mode by the interpreter's own code. */
static void add(int sub) {
  G(L_P); KAND(FLAG_D); IF();
  G(L_A); G(L_V); pack(); CALL(sub ? F_SBC : F_ADC); TEE(L_T); KAND(0xff); SET(L_A);
  G(L_T); K(8); B(W_SHRU); SET(L_P); unpack();
  ELSE();
  if (sub) { G(L_V); K(0xff); B(W_XOR); SET(L_V); }
  G(L_A); G(L_V); B(W_ADD); G(L_C); B(W_ADD); SET(L_T);
  G(L_P); KAND(0xbf); G(L_A); G(L_V); B(W_XOR); K(0xff); B(W_XOR); G(L_A); G(L_T); B(W_XOR); B(W_AND); KAND(0x80); K(1); B(W_SHRU); B(W_OR); SET(L_P);
  G(L_T); K(8); B(W_SHRU); SET(L_C);
  G(L_T); KAND(0xff); TEE(L_A); SET(L_NZ);
  END();
}

/* A shift, a rotate, a decrement or an increment of local `from`, into L_T and the flags. */
static void shifted(int kind, int from) {
  switch (kind) {
  case ASL: G(from); K(1); B(W_SHL); KAND(0xff); SET(L_T); G(from); K(7); B(W_SHRU); SET(L_C); break;
  case ROL: G(from); K(1); B(W_SHL); G(L_C); B(W_OR); KAND(0xff); SET(L_T); G(from); K(7); B(W_SHRU); SET(L_C); break;
  case LSR: G(from); K(1); B(W_SHRU); SET(L_T); G(from); KAND(1); SET(L_C); break;
  case ROR: G(from); K(1); B(W_SHRU); G(L_C); K(7); B(W_SHL); B(W_OR); SET(L_T); G(from); KAND(1); SET(L_C); break;
  case DEC: G(from); K(255); B(W_ADD); KAND(0xff); SET(L_T); break;
  default: G(from); K(1); B(W_ADD); KAND(0xff); SET(L_T); break;
  }
  G(L_T); SET(L_NZ);
}

static void compare(const Ins *in, int r) {
  rd(in); SET(L_V);
  G(r); G(L_V); B(W_GEU); SET(L_C);
  G(r); G(L_V); B(W_SUB); KAND(0xff); SET(L_NZ);
}
static void step_reg(int r, int by) { G(r); K(by); B(W_ADD); KAND(0xff); TEE(r); SET(L_NZ); }
static void copy(int from, int to) { G(from); TEE(to); SET(L_NZ); }

static void instruction(const Ins *in) {
  uint32_t next = (uint32_t)in->addr + in->len;
  /* Unless it is sure to end before the budget does, the interpreter's. */
  G(L_CYC); K(in->most); B(W_ADD); G(L_B); B(W_GES); IF(); leave(in->addr); END();
  address(in);
  G(L_CYC); K(in->cyc); B(W_ADD); SET(L_CYC);
  G(L_IC); K(1); B(W_ADD); SET(L_IC);
  int k = in->kind;
  if (is_branch(k)) {
    switch (k) {
    case BPL: G(L_NZ); KAND(0x180); B(W_EQZ); break;
    case BMI: G(L_NZ); KAND(0x180); break;
    case BVC: G(L_P); KAND(FLAG_V); B(W_EQZ); break;
    case BVS: G(L_P); KAND(FLAG_V); break;
    case BCC: G(L_C); B(W_EQZ); break;
    case BCS: G(L_C); break;
    case BNE: G(L_NZ); KAND(0xff); break;
    default: G(L_NZ); KAND(0xff); B(W_EQZ); break;
    }
    IF(); G(L_CYC); K(in->cross); B(W_ADD); SET(L_CYC); go(in->arg); END();
    return;
  }
  if (is_shift(k)) {
    if (in->mode == ACC) { shifted(k, L_A); G(L_T); SET(L_A); }
    else { rd(in); SET(L_V); shifted(k, L_V); wr(in, L_T); }
    return;
  }
  switch (k) {
  case ORA: G(L_A); rd(in); B(W_OR); TEE(L_A); SET(L_NZ); break;
  case AND: G(L_A); rd(in); B(W_AND); TEE(L_A); SET(L_NZ); break;
  case EOR: G(L_A); rd(in); B(W_XOR); TEE(L_A); SET(L_NZ); break;
  case ADC: rd(in); SET(L_V); add(0); break;
  case SBC: rd(in); SET(L_V); add(1); break;
  case LDA: rd(in); TEE(L_A); SET(L_NZ); break;
  case LDX: rd(in); TEE(L_X); SET(L_NZ); break;
  case LDY: rd(in); TEE(L_Y); SET(L_NZ); break;
  case CMP: compare(in, L_A); break;
  case CPX: compare(in, L_X); break;
  case CPY: compare(in, L_Y); break;
  case BIT:
    rd(in); SET(L_V);
    G(L_P); KAND(0xbf); G(L_V); KAND(0x40); B(W_OR); SET(L_P);
    G(L_V); KAND(0x80); K(1); B(W_SHL); G(L_A); G(L_V); B(W_AND); B(W_EQZ); B(W_EQZ); B(W_OR); SET(L_NZ);
    break;
  case STA: wr(in, L_A); break;
  case STX: wr(in, L_X); break;
  case STY: wr(in, L_Y); break;
  case TAX: copy(L_A, L_X); break;
  case TAY: copy(L_A, L_Y); break;
  case TXA: copy(L_X, L_A); break;
  case TYA: copy(L_Y, L_A); break;
  case TSX: copy(L_S, L_X); break;
  case TXS: G(L_X); SET(L_S); break;
  case INX: step_reg(L_X, 1); break;
  case INY: step_reg(L_Y, 1); break;
  case DEX: step_reg(L_X, 255); break;
  case DEY: step_reg(L_Y, 255); break;
  case CLC: K(0); SET(L_C); break;
  case SEC: K(1); SET(L_C); break;
  case CLV: G(L_P); KAND(0xbf); SET(L_P); break;
  case CLD: G(L_P); KAND(0xf7); SET(L_P); break;
  case SED: G(L_P); K(FLAG_D); B(W_OR); SET(L_P); break;
  case NOP: break;
  case JMP: go(in->arg); break;
  case JMI:
    rd_at(in->arg); rd_at((in->arg & 0xff00u) | ((in->arg + 1u) & 0xff)); K(8); B(W_SHL); B(W_OR); SET(L_PC);
    B(W_BR); U((uint32_t)(ifd + open_ + 1));
    break;
  case JSR:
    G(L_S); K((int32_t)((next - 1) >> 8)); push();
    G(L_S); K((int32_t)((next - 1) & 0xff)); push();
    go(in->arg);
    break;
  case RTS:
    pull(); SET(L_T); pull(); K(8); B(W_SHL); G(L_T); B(W_OR); K(1); B(W_ADD); KAND(0xffff); SET(L_PC);
    B(W_BR); U((uint32_t)(ifd + open_ + 1));
    break;
  case PHA: G(L_S); G(L_A); push(); break;
  case PHP: G(L_S); pack(); K(FLAG_B | FLAG_U); B(W_OR); push(); break;
  case PLA: pull(); TEE(L_A); SET(L_NZ); break;
  default: break;
  }
}

/* The block's function: (the instruction to start at) -> the instructions run. */
static void function(machine *m, const Ins *ins, int n, uint32_t end) {
  uint32_t cpu = (uint32_t)(uintptr_t)&m->cpu;
  static const struct { int local; size_t at; } regs[] = {
    { L_A, offsetof(cpu6502, a) }, { L_X, offsetof(cpu6502, x) }, { L_Y, offsetof(cpu6502, y) }, { L_S, offsetof(cpu6502, s) }, { L_P, offsetof(cpu6502, p) } };
  c = &body; body.n = 0;
  bins = ins; bn = n; ifd = 0;
  U(1); U(NLOCAL - 1); B(0x7f);
  for (int i = 0; i < 5; i++) { K(0); M(W_LOAD8U, cpu + (uint32_t)regs[i].at); SET(regs[i].local); }
  unpack();
  K(0); M(W_LOAD, (uint32_t)(uintptr_t)&jit_budget); SET(L_B);
  B(W_BLOCK); B(W_VOID);
  B(W_LOOP); B(W_VOID);
  for (int i = 0; i < n; i++) { B(W_BLOCK); B(W_VOID); }
  G(L_E); B(W_BRTABLE); U((uint32_t)n); for (int i = 0; i < n; i++) U((uint32_t)i); U(0);
  for (int i = 0; i < n; i++) {
    B(W_END);
    open_ = n - 1 - i;
    instruction(&ins[i]);
  }
  open_ = 0;
  leave(end & 0xffff);
  B(W_END); B(W_END);
  pack(); SET(L_P);
  for (int i = 0; i < 5; i++) { K(0); G(regs[i].local); M(W_STORE8, cpu + (uint32_t)regs[i].at); }
  K(0); G(L_PC); M(W_STORE16, cpu + (uint32_t)offsetof(cpu6502, pc));
  uint32_t now = (uint32_t)(uintptr_t)&m->now, count = cpu + (uint32_t)offsetof(cpu6502, instructions);
  K(0); K(0); M(W_LOAD64, now); G(L_CYC); B(W_EXTU); B(W_ADD64); M(W_STORE64, now);
  K(0); K(0); M(W_LOAD64, count); G(L_IC); B(W_EXTU); B(W_ADD64); M(W_STORE64, count);
  G(L_IC);
  B(W_END);
}

static uint32_t jit_store(uint32_t a, uint32_t v);

/* The module for one block, loaded: its function's table index, or -1. */
static int32_t load(machine *m, const Ins *ins, int n, uint32_t end) {
  function(m, ins, n, end);
  mod.n = 0; sec.n = 0; code.n = 0;
  put(&mod, "\0asm\1\0\0\0", 8);
  byte_to(&sec, 3);
  put(&sec, (const uint8_t[]){ 0x60, 1, 0x7f, 1, 0x7f }, 5);
  put(&sec, (const uint8_t[]){ 0x60, 2, 0x7f, 0x7f, 1, 0x7f }, 6);
  put(&sec, (const uint8_t[]){ 0x60, 3, 0x7f, 0x7f, 0x7f, 1, 0x7f }, 7);
  section(1, &sec);
  uleb_to(&sec, 1 + NIMPORT);
  name_to(&sec, "env"); name_to(&sec, "memory"); byte_to(&sec, 2); byte_to(&sec, 0); byte_to(&sec, 0);
  for (int k = 0; k < NIMPORT; k++) { char num[2] = { (char)('0' + k), 0 }; name_to(&sec, "fn"); name_to(&sec, num); byte_to(&sec, 0); byte_to(&sec, k < F_ADC ? 1 : 2); }
  section(2, &sec);
  byte_to(&sec, 1); byte_to(&sec, 0);
  section(3, &sec);
  byte_to(&sec, 1); name_to(&sec, "0"); byte_to(&sec, 0); byte_to(&sec, NIMPORT);
  section(7, &sec);
  byte_to(&code, 1); uleb_to(&code, (uint32_t)body.n); put(&code, body.p, body.n);
  section(10, &code);
  uint32_t funcs[NIMPORT] = { (uint32_t)(uintptr_t)jit_store, (uint32_t)(uintptr_t)machine_store_high, (uint32_t)(uintptr_t)machine_adc,
                              (uint32_t)(uintptr_t)machine_sbc };
  if (mod.bad || sec.bad || code.bad || body.bad) { mod.bad = sec.bad = code.bad = body.bad = 0; return -2; }
  return ossys_code_load(mod.p, mod.n, funcs, NIMPORT);
}

/* ---- blocks kept and dropped ---- */
static void drop(Blk *k) {
  for (int i = 0; i < k->n; i++) {
    uint32_t a = k->at[i], *mp = page_for(k->slot < 0 ? cur_slot : k->slot, a, 0);
    if (mp && (mp[a & 0xff] & JIT_HERE) && (int32_t)JIT_FN(mp[a & 0xff]) == k->fn) mp[a & 0xff] = a < 0x8000 && never_page[a >> 8] ? JIT_NEVER : 0;
  }
  if (k->start < 0x8000) {
    for (uint32_t a = k->start; a < k->end; a++) ram_code[a]--;
    for (uint32_t p = k->start >> 8; p <= (k->end - 1) >> 8; p++) jit_watch[p]--;
  }
  if (k->slot >= 0) slot_live[k->slot]--;
  dead[ndead++] = k->fn; jit_pending = 1;
  k->live = 0; nlive--; code_bytes -= k->bytes; st.dropped++;
}

void jit_reap(void) {
  for (int i = 0; i < ndead; i++) ossys_code_unload(dead[i]);
  ndead = 0; jit_pending = 0;
}

void jit_flush(void) {
  if (!jit_on) return;
  jit_reap();                           /* (never called from inside a block: the list cannot then pass its size) */
  for (int i = 0; i < NBLK && nlive; i++) if (blk[i].live) drop(&blk[i]);
  for (int p = 0; p < 256; p++) if ((p < 0x80 || p >= 0xc0) && jit_map[p]) memset(jit_map[p], 0, 256 * sizeof(uint32_t));
  for (int s = 0; s < 16; s++) for (int p = 0; p < 64; p++) if (slotmap[s][p]) memset(slotmap[s][p], 0, 256 * sizeof(uint32_t));
  memset(drops, 0, sizeof drops); memset(never_page, 0, sizeof never_page);
  st.flushes++;
}

void jit_ram_written(uint16_t a) {
  if (a >= 0x8000 || !ram_code[a]) return;
  if (drops[a >> 8] < 255 && ++drops[a >> 8] > DROPS) never_page[a >> 8] = 1;
  for (int i = 0; i < NBLK; i++) if (blk[i].live && blk[i].start <= a && a < blk[i].end && blk[i].start < 0x8000) drop(&blk[i]);
}

/* A block's store to a page of RAM that is watched: 1 if translated code went with it (the block is to return). */
static uint32_t jit_store(uint32_t a, uint32_t v) {
  mach->ram[a] = (uint8_t)v;
  if (!ram_code[a]) return 0;
  jit_ram_written((uint16_t)a);
  return 1;
}

void jit_slot_written(int slot) {
  if (!slot_live[slot]) return;
  for (int i = 0; i < NBLK; i++) if (blk[i].live && blk[i].slot == slot) drop(&blk[i]);
}

static void translate(machine *m, uint32_t pc, uint32_t *e) {
  static Ins ins[MAXN];
  uint32_t end;
  int n = off ? 0 : decode(m, pc, ins, &end);
  if (!n) { *e = JIT_NEVER; st.refused++; return; }
  if (pc < 0x8000) {                    /* (the counts are bytes: no more than they hold) */
    int full = 0;
    for (uint32_t a = pc; a < end; a++) full |= ram_code[a] == 255 || jit_watch[a >> 8] == 255;
    if (full) { *e = JIT_NEVER; st.refused++; return; }
  }
  if (nlive == NBLK || code_bytes > CODE_MOST) { jit_flush(); jit_reap(); }     /* (no block is running here) */
  int32_t fn = load(m, ins, n, end);
  if (fn < 0) {
    char why[200] = "a block too long";
    if (fn != -2) ossys_code_error(why, sizeof why);
    fprintf(stderr, "beeb: the 6502 translator is off: %s\n", why);
    off = 1; *e = JIT_NEVER;
    return;
  }
  Blk *k = blk;
  while (k->live) k++;
  int slot = pc >= 0x8000 && pc < 0xc000 ? cur_slot : -1;
  *k = (Blk){ .start = pc, .end = end, .bytes = (uint32_t)mod.n, .fn = fn, .slot = (int8_t)slot, .live = 1, .n = (uint8_t)n };
  for (int i = 0; i < n; i++) {
    k->at[i] = ins[i].addr;
    uint32_t *mp = page_for(cur_slot, ins[i].addr, 1);
    if (mp) mp[ins[i].addr & 0xff] = JIT_HERE | (uint32_t)fn << 6 | (uint32_t)i;
  }
  if (pc < 0x8000) {
    for (uint32_t a = pc; a < end; a++) ram_code[a]++;
    for (uint32_t p = pc >> 8; p <= (end - 1) >> 8; p++) jit_watch[p]++;
  }
  if (slot >= 0) slot_live[slot]++;
  nlive++; code_bytes += k->bytes;
  st.blocks++; st.insns += (unsigned long)n; st.bytes += mod.n;
}

void jit_cold(machine *m, uint16_t pc) {
  uint32_t *mp = page_for(cur_slot, pc, 1);
  if (!mp) return;
  uint32_t *e = &mp[pc & 0xff];
  if (++*e >= HOT) translate(m, pc, e);
}

void jit_configure(machine *m, int wanted) {
  const char *env = getenv("BEEB_TRANSLATE");
  if (env && *env) wanted = strcmp(env, "0") != 0;
  mach = m;
  table();
  RAM = (uint32_t)(uintptr_t)m->ram; MOS = (uint32_t)(uintptr_t)m->mos; RDP = (uint32_t)(uintptr_t)m->rd_page;
  WATCH = (uint32_t)(uintptr_t)jit_watch;
  jit_on = wanted;
  jit_paged(m->romsel);
}

void jit_report(FILE *f) {
  if (!jit_on) { fprintf(f, "translator off\n"); return; }
  fprintf(f, "translator %lu blocks of %lu instructions in %lu bytes, %d live in %u bytes, %lu dropped, %lu flushes, %lu starts refused%s\n",
          st.blocks, st.insns, st.bytes, nlive, (unsigned)code_bytes, st.dropped, st.flushes, st.refused, off ? ", turned off" : "");
}

#endif
