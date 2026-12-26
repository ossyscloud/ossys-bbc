/* The 6502 on a flat 64 KiB of RAM, for the test suites (tools/cputests.ts fetches them):
 *   beeb --cputest <file>   SingleStepTests' cases, one a line: each instruction's registers, memory and every bus
 *                           cycle (address, value, read or write) compared with what the case expects
 *   beeb --dormann <file>   Klaus Dormann's functional test: loaded at 0, run from &400 until it loops on itself;
 *                           it passed if that is at its success address (&3469 in the binary as published)
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#include "beeb.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t ram[65536];
static struct { uint16_t a; uint8_t v, w; } trace[64];
static int ntrace;

static uint8_t t_read(uint16_t a) { if (ntrace < 64) trace[ntrace++] = (typeof(trace[0])){ a, ram[a], 0 }; return ram[a]; }
static void t_write(uint16_t a, uint8_t v) { if (ntrace < 64) trace[ntrace++] = (typeof(trace[0])){ a, v, 1 }; ram[a] = v; }

#define RD(a) t_read(a)
#define WR(a, v) t_write(a, v)
#define IRQ_LINE() 0
#define CPU_STEP test_step
#include "cpu6502_exec.h"
#undef RD
#undef WR
#undef IRQ_LINE
#undef CPU_STEP
#undef CPU_POLL
#undef CR
#undef CW
#undef PUSH
#undef SETNZ

typedef struct { int pc, s, a, x, y, p, n; int ram[64][2]; } st_t;

static int read_state(char **p, st_t *st) {
  int *f[] = { &st->pc, &st->s, &st->a, &st->x, &st->y, &st->p, &st->n };
  for (int i = 0; i < 7; i++) *f[i] = (int)strtol(*p, p, 10);
  if (st->n < 0 || st->n > 64) return -1;
  for (int i = 0; i < st->n; i++) { st->ram[i][0] = (int)strtol(*p, p, 10); st->ram[i][1] = (int)strtol(*p, p, 10); }
  return 0;
}

static char *word(char **p) {
  while (**p == ' ') (*p)++;
  char *w = *p;
  while (**p && **p != ' ' && **p != '\n') (*p)++;
  if (**p) { **p = 0; (*p)++; }
  return w;
}

int cputest_run(const char *file) {
  FILE *f = fopen(file, "r");
  if (!f) { perror(file); return 2; }
  static char line[16384];
  int passed = 0, failed = 0, lineno = 0;
  while (fgets(line, sizeof line, f)) {
    lineno++;
    char *p = line;
    st_t in, out;
    if (strcmp(word(&p), "I") || read_state(&p, &in) || strcmp(word(&p), "F") || read_state(&p, &out) || strcmp(word(&p), "C")) {
      fprintf(stderr, "%s:%d: not a case\n", file, lineno); fclose(f); return 2;
    }
    int ncyc = (int)strtol(p, &p, 10);
    cpu6502 c = { .pc = (uint16_t)in.pc, .s = (uint8_t)in.s, .a = (uint8_t)in.a, .x = (uint8_t)in.x, .y = (uint8_t)in.y, .p = (uint8_t)in.p };
    for (int i = 0; i < in.n; i++) ram[in.ram[i][0]] = (uint8_t)in.ram[i][1];
    ntrace = 0;
    test_step(&c);
    char why[160] = "";
    if (c.pc != out.pc || c.s != out.s || c.a != out.a || c.x != out.x || c.y != out.y || c.p != out.p)
      snprintf(why, sizeof why, "registers pc %04x s %02x a %02x x %02x y %02x p %02x, wanted %04x %02x %02x %02x %02x %02x",
               c.pc, c.s, c.a, c.x, c.y, c.p, out.pc, out.s, out.a, out.x, out.y, out.p);
    for (int i = 0; i < out.n && !why[0]; i++)
      if (ram[out.ram[i][0]] != out.ram[i][1]) snprintf(why, sizeof why, "memory %04x is %02x, wanted %02x", out.ram[i][0], ram[out.ram[i][0]], out.ram[i][1]);
    if (!why[0] && ntrace != ncyc) snprintf(why, sizeof why, "%d cycles, wanted %d", ntrace, ncyc);
    for (int i = 0; i < ncyc && !why[0]; i++) {
      int a = (int)strtol(p, &p, 10), v = (int)strtol(p, &p, 10);
      char *k = word(&p);
      if (trace[i].a != a || trace[i].v != v || trace[i].w != (k[0] == 'w'))
        snprintf(why, sizeof why, "cycle %d: %c %04x %02x, wanted %c %04x %02x", i + 1, trace[i].w ? 'w' : 'r', trace[i].a, trace[i].v, k[0], a, v);
    }
    if (why[0]) {
      if (failed < 40) fprintf(stderr, "case %d (opcode %02x): %s\n", lineno, in.ram[0][1], why);
      failed++;
    } else passed++;
  }
  fclose(f);
  printf("cputest: %d passed, %d failed\n", passed, failed);
  return failed ? 1 : 0;
}

int cputest_dormann(const char *file) {
  FILE *f = fopen(file, "rb");
  if (!f || fread(ram, 1, sizeof ram, f) != sizeof ram) { perror(file); if (f) fclose(f); return 2; }
  fclose(f);
  cpu6502 c = { .pc = 0x400, .s = 0xff, .p = FLAG_U | FLAG_I };
  uint16_t last = 0xffff;
  for (long i = 0; i < 200000000L; i++) {
    ntrace = 0;
    test_step(&c);
    if (c.pc == last) break;
    last = c.pc;
  }
  printf("dormann: stopped at %04x after %llu instructions\n", c.pc, (unsigned long long)c.instructions);
  return c.pc == 0x3469 ? 0 : 1;
}
