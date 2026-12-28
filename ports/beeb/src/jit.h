/* The 6502 translator (jit.c): hot 6502 code turned into WebAssembly while it runs and loaded into the program with
 * ossys_code_load (ossys/code.h), as the RISC OS personality's ARM translator is. The interpreter (cpu6502_exec.h, through
 * machine.c) stays the machine's definition: translated code runs only stretches in which nothing but the processor and
 * memory is touched and no event falls, counts every cycle the interpreter would have, and hands back to it for
 * everything else. Natively (the tests' build) there is no translator and jit_on stays 0.
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#ifndef BEEB_JIT_H
#define BEEB_JIT_H
#include "beeb.h"

/* An address's entry in jit_map[address >> 8] (a page of 256, made when code first runs there; the pages of &8000 to
 * &BFFF are those of the ROM paged in): JIT_HERE with the function's table index and the instruction's place in its
 * block; JIT_NEVER where nothing is to be translated; otherwise how often the interpreter has started there. */
#define JIT_HERE 0x80000000u
#define JIT_NEVER 0x7fffffffu
#define JIT_FN(e) (((e) >> 6) & 0x1ffffffu)
#define JIT_AT(e) ((e) & 63u)
#define JIT_MOST 7                   /* the cycles of the longest instruction translated */

extern int jit_on;                   /* the translator is in use */
extern uint32_t *jit_map[256];
extern uint8_t jit_watch[128];       /* each page of RAM: how many blocks have code there (writes look) */
extern int32_t jit_budget;           /* cycles a block may run to: until the next event, or the end of the run */
extern int jit_pending;              /* blocks were dropped: jit_reap unloads them, once none is running */

/* The switch: BEEB_TRANSLATE=0 in the environment or the setting `translate` off leaves the interpreter alone. */
void jit_configure(machine *m, int wanted);
/* The interpreter is about to run the instruction at pc, which has no translation: counted, and translated once hot. */
void jit_cold(machine *m, uint16_t pc);
/* A byte of RAM in a page that holds translated code was written: the blocks made from it are dropped. */
void jit_ram_written(uint16_t a);
/* Sideways RAM in a slot was written; the ROM paged in changed; everything is to go (a reset, a state loaded). */
void jit_slot_written(int slot);
void jit_paged(int slot);
void jit_flush(void);
void jit_reap(void);
void jit_report(FILE *f);

/* machine.c's, for generated code: a store at or above &8000 (1 if translated code went with it), and ADC and SBC in
 * decimal mode as the interpreter does them (a and p in, a | p << 8 out). */
uint32_t machine_store_high(uint32_t a, uint32_t v);
uint32_t machine_adc(uint32_t a, uint32_t v, uint32_t p);
uint32_t machine_sbc(uint32_t a, uint32_t v, uint32_t p);

#endif
