/* The 6522 VIA, as its data sheet describes it: two ports with their data direction registers and handshake lines
 * (CA1, CA2, CB1, CB2), two timers, the interrupt flag and enable registers. The Model B has two: the system VIA at
 * &FE40 (the keyboard, the sound chip's data bus, the addressable latch, vertical sync on CA1, the analogue converter on
 * CB1) and the user VIA at &FE60 (the printer and the user port).
 *
 * The timers are not ticked: each is a count as of a tick of the 1 MHz clock, from which its value at any later tick is
 * worked out, and the scheduler is asked to come back at its next underflow, when the interrupt is due. Timer 1 counts
 * N, N-1, ... 0, then &FFFF, where its flag is set; free-running it then reloads N (a period of N + 2 ticks), one-shot it
 * counts on down. Timer 2 is one-shot only (its pulse-counting mode is taken as counting nothing).
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#include "beeb.h"

uint8_t machine_via_port_in(machine *m, int which, int port);
void machine_via_port_out(machine *m, int which, int port, uint8_t value);
void machine_via_irq_changed(machine *m);

enum { IFR_CA2 = 1, IFR_CA1 = 2, IFR_SR = 4, IFR_CB2 = 8, IFR_CB1 = 16, IFR_T2 = 32, IFR_T1 = 64 };

static int freerun(const via *v) { return (v->acr & 0x40) != 0; }

static uint32_t t1_value(const via *v, uint64_t tick) {
  if (tick < v->t1at) return v->c1;
  uint64_t d = tick - v->t1at;
  if (d <= v->c1) return (uint32_t)(v->c1 - d);
  d -= (uint64_t)v->c1 + 1;
  if (freerun(v)) {
    uint64_t period = (uint64_t)v->t1l + 2, pos = d % period;
    return pos == 0 ? 0xffff : (uint32_t)(v->t1l - (pos - 1));
  }
  return (uint32_t)((0xffff - d) & 0xffff);
}

static uint32_t t2_value(const via *v, uint64_t tick) {
  if (tick < v->t2at) return v->c2;
  if (v->acr & 0x20) return v->c2;     /* counting pulses on PB6: none come */
  return (uint32_t)((v->c2 - (tick - v->t2at)) & 0xffff);
}

/* The tick of a timer's first underflow (its value &FFFF) after tick `after`. */
static uint64_t t1_next(const via *v, uint64_t after) {
  uint64_t first = v->t1at + v->c1 + 1;
  if (after < first) return first;
  uint64_t period = freerun(v) ? (uint64_t)v->t1l + 2 : 0x10000;
  return first + ((after - first) / period + 1) * period;
}
static uint64_t t2_next(const via *v, uint64_t after) {
  if (v->acr & 0x20) return NEVER;
  uint64_t first = v->t2at + v->c2 + 1;
  if (after < first) return first;
  return first + ((after - first) / 0x10000 + 1) * 0x10000;
}

static void irq_update(via *v) { machine_via_irq_changed(v->m); }

static void reschedule(via *v) {
  uint64_t due = NEVER;
  if (v->t1armed || freerun(v)) due = t1_next(v, v->t1done);
  if (v->t2armed) { uint64_t d2 = t2_next(v, v->t2done); if (d2 < due) due = d2; }
  v->due = due == NEVER ? NEVER : due * 2;
  machine_due(v->m);
}

/* Timer 1 restated as of tick, so that a change to its latch (to `latch`) or its mode applies from there on: at &FFFF
 * in free-running mode, the next tick reloads the new latch. */
static void t1_rebase(via *v, uint64_t tick, uint16_t latch) {
  if (tick < v->t1at) { v->t1l = latch; return; }
  uint64_t d = tick - v->t1at;
  if (d <= v->c1) { v->c1 = (uint32_t)(v->c1 - d); v->t1at = tick; }
  else if (freerun(v)) {
    d -= (uint64_t)v->c1 + 1;
    uint64_t period = (uint64_t)v->t1l + 2, pos = d % period;
    if (pos == 0) { v->c1 = latch; v->t1at = tick - latch - 1; }
    else { v->c1 = (uint32_t)(v->t1l - (pos - 1)); v->t1at = tick; }
  } else { v->c1 = t1_value(v, tick); v->t1at = tick; }
  v->t1l = latch;
}

void via_event(via *v, uint64_t tick) {
  /* The underflows up to tick, each raising its flag once however late this is. */
  if (v->t1armed || freerun(v)) {
    uint64_t u = t1_next(v, v->t1done);
    if (u <= tick) {
      v->ifr |= IFR_T1;
      if (v->acr & 0x80) v->pb7 ^= 1;
      if (!freerun(v)) v->t1armed = 0;
      while (u <= tick) { v->t1done = u; u = t1_next(v, u); }
    }
  }
  if (v->t2armed) {
    uint64_t u = t2_next(v, v->t2done);
    if (u <= tick) { v->ifr |= IFR_T2; v->t2armed = 0; v->t2done = u; }
  }
  irq_update(v);
  reschedule(v);
}

void via_reset(via *v) {
  v->ora = v->orb = v->ddra = v->ddrb = v->acr = v->pcr = v->ifr = v->ier = v->sr = 0;
  v->t1l = v->t2l = 0xffff;
  v->c1 = v->c2 = 0xffff; v->t1at = v->t2at = 0;
  v->t1armed = v->t2armed = 0; v->pb7 = 1;
  v->ca1 = v->ca2 = v->cb1 = v->cb2 = 1;
  v->due = NEVER; v->t1done = v->t2done = 0;
}

static int ca2_independent(const via *v) { return (v->pcr & 0x0a) == 0x02; }
static int cb2_independent(const via *v) { return (v->pcr & 0xa0) == 0x20; }

uint8_t via_read(via *v, int reg, uint64_t tick) {
  uint8_t r;
  switch (reg & 15) {
  case 0: {
    uint8_t in = machine_via_port_in(v->m, v->which, 1);
    r = (uint8_t)((v->orb & v->ddrb) | (in & ~v->ddrb));
    if (v->acr & 0x80) r = (uint8_t)((r & 0x7f) | (v->pb7 << 7));
    v->ifr &= (uint8_t)~(IFR_CB1 | (cb2_independent(v) ? 0 : IFR_CB2));
    irq_update(v);
    return r;
  }
  case 1: case 15: {
    uint8_t in = machine_via_port_in(v->m, v->which, 0);
    r = (uint8_t)((v->ora & v->ddra) | (in & ~v->ddra));
    if ((reg & 15) == 1) { v->ifr &= (uint8_t)~(IFR_CA1 | (ca2_independent(v) ? 0 : IFR_CA2)); irq_update(v); }
    return r;
  }
  case 2: return v->ddrb;
  case 3: return v->ddra;
  case 4: r = (uint8_t)t1_value(v, tick); v->ifr &= ~IFR_T1; irq_update(v); return r;
  case 5: return (uint8_t)(t1_value(v, tick) >> 8);
  case 6: return (uint8_t)v->t1l;
  case 7: return (uint8_t)(v->t1l >> 8);
  case 8: r = (uint8_t)t2_value(v, tick); v->ifr &= ~IFR_T2; irq_update(v); return r;
  case 9: return (uint8_t)(t2_value(v, tick) >> 8);
  case 10: return v->sr;
  case 11: return v->acr;
  case 12: return v->pcr;
  case 13: return (uint8_t)(v->ifr | (via_irq(v) ? 0x80 : 0));
  case 14: return (uint8_t)(v->ier | 0x80);
  }
  return 0xff;
}

static void port_out(via *v, int port) {
  if (port) machine_via_port_out(v->m, v->which, 1, (uint8_t)(v->orb | ~v->ddrb));
  else machine_via_port_out(v->m, v->which, 0, (uint8_t)(v->ora | ~v->ddra));
}

void via_write(via *v, int reg, uint8_t val, uint64_t tick) {
  switch (reg & 15) {
  case 0:
    v->orb = val; port_out(v, 1);
    v->ifr &= (uint8_t)~(IFR_CB1 | (cb2_independent(v) ? 0 : IFR_CB2));
    irq_update(v);
    break;
  case 1: case 15:
    v->ora = val; port_out(v, 0);
    if ((reg & 15) == 1) { v->ifr &= (uint8_t)~(IFR_CA1 | (ca2_independent(v) ? 0 : IFR_CA2)); irq_update(v); }
    break;
  case 2: v->ddrb = val; port_out(v, 1); break;
  case 3: v->ddra = val; port_out(v, 0); break;
  case 4: case 6: t1_rebase(v, tick, (uint16_t)((v->t1l & 0xff00) | val)); reschedule(v); break;
  case 7: t1_rebase(v, tick, (uint16_t)((v->t1l & 0x00ff) | (val << 8))); v->ifr &= ~IFR_T1; irq_update(v); reschedule(v); break;
  case 5:
    v->t1l = (uint16_t)((v->t1l & 0x00ff) | (val << 8));
    v->c1 = v->t1l; v->t1at = tick + 1; v->t1done = tick; v->t1armed = 1;
    v->ifr &= ~IFR_T1; irq_update(v);
    if (v->acr & 0x80) v->pb7 = 0;
    reschedule(v);
    break;
  case 8: v->t2l = (uint16_t)((v->t2l & 0xff00) | val); break;
  case 9:
    v->t2l = (uint16_t)((v->t2l & 0x00ff) | (val << 8));
    v->c2 = v->t2l; v->t2at = tick + 1; v->t2done = tick; v->t2armed = 1;
    v->ifr &= ~IFR_T2; irq_update(v);
    reschedule(v);
    break;
  case 10: v->sr = val; break;
  case 11: t1_rebase(v, tick, v->t1l); v->c2 = t2_value(v, tick); v->t2at = tick; v->acr = val; reschedule(v); break;
  case 12: v->pcr = val; break;
  case 13: v->ifr &= (uint8_t)~(val & 0x7f); irq_update(v); break;
  case 14:
    if (val & 0x80) v->ier |= val & 0x7f; else v->ier &= (uint8_t)~(val & 0x7f);
    irq_update(v);
    break;
  }
}

/* An input line changes: its flag is set on the edge the PCR asks for. */
void via_set_ca1(via *v, int level, uint64_t tick) {
  (void)tick;
  level = !!level;
  if (level == v->ca1) return;
  if ((v->pcr & 1) ? level : !level) { v->ifr |= IFR_CA1; irq_update(v); }
  v->ca1 = (uint8_t)level;
}
void via_set_ca2(via *v, int level, uint64_t tick) {
  (void)tick;
  level = !!level;
  if (level == v->ca2) return;
  if (!(v->pcr & 0x08) && ((v->pcr & 0x04) ? level : !level)) { v->ifr |= IFR_CA2; irq_update(v); }
  v->ca2 = (uint8_t)level;
}
void via_set_cb1(via *v, int level, uint64_t tick) {
  (void)tick;
  level = !!level;
  if (level == v->cb1) return;
  if ((v->pcr & 0x10) ? level : !level) { v->ifr |= IFR_CB1; irq_update(v); }
  v->cb1 = (uint8_t)level;
}
