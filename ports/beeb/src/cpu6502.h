/* A 6502, cycle by cycle: one bus access for each cycle, in the order the chip makes them (dummy reads and writes
 * included), decimal mode, and the interrupt lines sampled as the chip samples them, before an instruction's last
 * cycle. The NMOS chip of the Model B with the undocumented opcodes programs use; the variant field leaves room for the
 * 65C12 of the Master and the 65C02 of a second processor.
 *
 * The instructions are in cpu6502_exec.h, included by each user with its own bus (macros RD, WR and IRQ_LINE), so that
 * the machine's bus is called directly rather than through a pointer: see that file's header.
 * Written from the MOS Technology data sheets and the 6502's documented cycle behaviour.
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#ifndef BEEB_CPU6502_H
#define BEEB_CPU6502_H
#include <stdint.h>

enum { CPU_NMOS = 0, CPU_65C12 = 1, CPU_65C02 = 2 };
enum { FLAG_C = 1, FLAG_Z = 2, FLAG_I = 4, FLAG_D = 8, FLAG_B = 16, FLAG_U = 32, FLAG_V = 64, FLAG_N = 128 };

typedef struct cpu6502 {
  uint16_t pc;
  uint8_t a, x, y, s, p;
  uint8_t variant;
  uint8_t jammed;        /* a KIL opcode stopped it: only reset starts it again */
  uint8_t nmi_edge;      /* the NMI line went low and has not been answered yet */
  uint8_t ip_now, ip_prev;  /* an interrupt wanted, as sampled at the start of this cycle and of the one before */
  uint8_t no_poll;       /* (a taken branch without a page crossing does not sample in its last cycle) */
  uint8_t reset;         /* a reset is pending: the next step runs the reset sequence */
  uint64_t instructions;
} cpu6502;

#endif
