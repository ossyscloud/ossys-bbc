/* The Model B: its memory map, its bus, the scheduler, and the glue between the devices.
 *
 * Memory: 32K of RAM at &0000, the paged ROM chosen by ROMSEL (&FE30) at &8000, the MOS at &C000, with the I/O pages
 * FRED (&FC), JIM (&FD) and SHEILA (&FE) between. Reads of RAM and ROM go through a table of 256 pages; writes reach
 * RAM (and sideways RAM, where a slot holds some) and the devices only.
 *
 * Each bus access is one cycle of the 2 MHz clock; one to the devices on the 1 MHz bus (FRED, JIM, the CRTC, the
 * ACIA, the serial ULA, both VIAs, the disc controller, Econet, the converter) is stretched to the next 1 MHz edge and
 * a whole 1 MHz cycle, as the board's clock stretching does. The video ULA, ROMSEL and the Tube are not stretched.
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#include "beeb.h"
#include "jit.h"
#include <stdio.h>
#include <string.h>

static uint8_t empty_page[256];

void machine_due(machine *m) {
  uint64_t d = m->sysvia.due;
  if (m->uservia.due < d) d = m->uservia.due;
  if (m->vid.due < d) d = m->vid.due;
  if (m->adc_due < d) d = m->adc_due;
  if (m->fdc.due < d) d = m->fdc.due;
  m->due = d;
}

static void events(machine *m) {
  uint64_t now = m->now;
  if (m->vid.due <= now) video_catchup(&m->vid, now);
  if (m->sysvia.due <= now) via_event(&m->sysvia, now >> 1);
  if (m->uservia.due <= now) via_event(&m->uservia, now >> 1);
  if (m->fdc.due <= now) fdc_event(&m->fdc, now);
  if (m->adc_due <= now) {
    /* The conversion is done: the status says so, and end of conversion (CB1 of the system VIA) falls. */
    int ch = m->adc_status & 3;
    uint16_t val = m->adc_value[ch];
    m->adc_hi = (uint8_t)(val >> 8); m->adc_lo = (uint8_t)(val & 0xf0);
    m->adc_status = (uint8_t)((m->adc_status & 0x0f) | ((val >> 10) & 0x30));
    m->adc_due = NEVER;
    via_set_cb1(&m->sysvia, 0, now >> 1);
  }
  machine_due(m);
}

static inline void tick(machine *m, int n) {
  m->now += (uint64_t)n;
  if (m->now >= m->due) events(m);
}

void machine_via_irq_changed(machine *m) { (void)m; }

/* The keyboard's interrupt (CA2 of the system VIA): a key in rows 1 to 7 of the column the keyboard's counter is at.
 * Scanning by itself (the latch's bit 3 high) the counter runs through every column; otherwise it holds the column on
 * port A. */
static void key_interrupt(machine *m) {
  int any = 0;
  if (m->latch & 8) {
    for (int k = 16; k < 128 && !any; k++) if ((k & 15) < 10 && m->keys[k]) any = 1;
  } else {
    int col = m->sysa_out & 15;
    for (int row = 1; row < 8 && !any; row++) if (m->keys[row * 16 + col]) any = 1;
  }
  if (any != m->key_irq_line) { m->key_irq_line = any; via_set_ca2(&m->sysvia, any, m->now >> 1); }
}

static int key_pressed(const machine *m, int k) {
  int row = (k >> 4) & 7, col = k & 15;
  if (row == 0 && col >= 2 && col <= 9) return (m->links >> (9 - col)) & 1;
  if (col > 9) return 0;
  return m->keys[row * 16 + col] != 0;
}

void machine_key(machine *m, int key, int down) {
  if (key < 0 || key >= 128) return;
  if (down) { if (m->keys[key] < 255) m->keys[key]++; }
  else if (m->keys[key]) m->keys[key]--;
  key_interrupt(m);
}

uint8_t machine_via_port_in(machine *m, int which, int port) {
  if (which == 0 && port == 0) {
    /* The slow data bus: with the keyboard enabled for reading (latch bit 3 low), bit 7 is the key PA0-PA6 name. */
    if (!(m->latch & 8)) return (uint8_t)((m->sysa_out & 0x7f) | (key_pressed(m, m->sysa_out & 0x7f) ? 0x80 : 0));
    return 0xff;
  }
  if (which == 0 && port == 1) return 0xff;   /* fire buttons not pressed (PB4, PB5); no speech chip (PB6, PB7) */
  return 0xff;
}

void machine_via_port_out(machine *m, int which, int port, uint8_t value) {
  if (which != 0) return;
  if (port == 0) { m->sysa_out = value; if (!(m->latch & 8)) key_interrupt(m); return; }
  /* Port B's bits 0 to 3: the addressable latch, bit 3 the value for the bit bits 0 to 2 name. */
  int bit = value & 7;
  uint8_t old = m->latch;
  if (value & 8) m->latch |= (uint8_t)(1 << bit); else m->latch &= (uint8_t)~(1 << bit);
  if ((old ^ m->latch) & 8) key_interrupt(m);
  /* Bit 0 is the sound chip's write enable, active low: as it falls, the chip takes the byte on the slow data bus. */
  if ((old & 1) && !(m->latch & 1)) psg_write(&m->psg, m->sysa_out, m->now);
}

void machine_vsync(machine *m, int active) {
  /* The 6845's vertical sync, inverted, is the system VIA's CA1. */
  via_set_ca1(&m->sysvia, !active, m->now >> 1);
  if (active && m->want_hash) {
    /* (Tests: the frame just finished, its hash printed and, with -shot, its picture written.) */
    m->want_hash = 0;
    printf("frame %016llx\n", (unsigned long long)frame_hash(m->fb));
    fflush(stdout);
    if (m->shot_once[0]) { png_write(m->shot_once, m->fb, BEEB_W, BEEB_H); m->shot_once[0] = 0; }
    else if (m->shot) {
      char path[600];
      snprintf(path, sizeof path, "%s-%d.png", m->shot, m->shots++);
      png_write(path, m->fb, BEEB_W, BEEB_H);
    }
  }
}

uint8_t machine_screen_byte(machine *m, uint16_t addr) { return m->ram[addr & 0x7fff]; }

void machine_page_roms(machine *m) {
  for (int p = 0; p < 0x80; p++) m->rd_page[p] = m->ram + p * 256;
  for (int p = 0x80; p < 0xc0; p++) m->rd_page[p] = m->rom_kind[m->romsel] ? m->roms[m->romsel] + (p - 0x80) * 256 : empty_page;
  for (int p = 0xc0; p < 0x100; p++) m->rd_page[p] = m->mos + (p - 0xc0) * 256;
  jit_paged(m->romsel);
}

static int slow(uint16_t a) {
  if (a < 0xfe00) return 1;                          /* FRED, JIM */
  uint8_t lo = a & 0xff;
  return lo < 0x20 || (lo >= 0x40 && lo < 0xe0);     /* not the video ULA, ROMSEL or the Tube */
}

static uint8_t io_read(machine *m, uint16_t a) {
  if (slow(a)) tick(m, (m->now & 1) ? 2 : 1);
  tick(m, 1);
  uint64_t t = m->now >> 1;
  if (a < 0xfe00) return 0xff;
  uint8_t lo = a & 0xff;
  switch (lo & 0xe0) {
  case 0x00:
    if (lo < 0x08) { video_catchup(&m->vid, m->now); return video_crtc_read(&m->vid, lo & 7); }
    if (lo < 0x10) return (lo & 1) ? 0x00 : 0x02;    /* the ACIA: transmit register empty, nothing received */
    return 0xfe;
  case 0x20: return 0xfe;                            /* the video ULA and ROMSEL are written only */
  case 0x40: return via_read(&m->sysvia, lo & 15, t);
  case 0x60: return via_read(&m->uservia, lo & 15, t);
  case 0x80: return fdc_read(&m->fdc, lo & 7);      /* the 8271, its eight addresses repeated to &FE9F */
  case 0xc0:
    switch (lo & 3) {
    case 0: return m->adc_status | (m->adc_due != NEVER ? 0xc0 : 0x40);
    case 1: return m->adc_hi;
    case 2: return m->adc_lo;
    }
    return 0;
  }
  return 0xfe;
}

static void io_write(machine *m, uint16_t a, uint8_t v) {
  if (slow(a)) tick(m, (m->now & 1) ? 2 : 1);
  tick(m, 1);
  uint64_t t = m->now >> 1;
  if (a < 0xfe00) {
    if (m->test_port && a >= 0xfce0 && a <= 0xfce2) {
      if (a == 0xfce0) { putchar(v); if (v == '\n') fflush(stdout); }
      else if (a == 0xfce1) m->want_hash = 1;
      else m->test_exit = v;
    }
    return;
  }
  uint8_t lo = a & 0xff;
  switch (lo & 0xe0) {
  case 0x00:
    if (lo < 0x08) { video_catchup(&m->vid, m->now); video_crtc_write(&m->vid, lo & 7, v); machine_due(m); }
    return;
  case 0x20:
    if (lo < 0x30) { video_catchup(&m->vid, m->now); video_ula_write(&m->vid, lo & 1, v); machine_due(m); }
    else { m->romsel = v & 15; machine_page_roms(m); }
    return;
  case 0x40: via_write(&m->sysvia, lo & 15, v, t); return;
  case 0x60: via_write(&m->uservia, lo & 15, v, t); return;
  case 0x80: fdc_write(&m->fdc, lo & 7, v); return;
  case 0xc0:
    if ((lo & 3) == 0) {
      /* Start a conversion: 4 ms for 8 bits, 10 ms for 10. End of conversion goes high until it is done. */
      m->adc_status = v & 0x0f;
      m->adc_due = m->now + (uint64_t)((v & 8) ? 20000 : 8000);
      via_set_cb1(&m->sysvia, 1, t);
      machine_due(m);
    }
    return;
  }
}

static inline uint8_t bus_read(machine *m, uint16_t a) {
  if (a < 0xfc00 || a >= 0xff00) { tick(m, 1); return m->rd_page[a >> 8][a & 0xff]; }
  return io_read(m, a);
}

static inline void bus_write(machine *m, uint16_t a, uint8_t v) {
  /* (A page that holds translated code is watched: jit.c.) */
  if (a < 0x8000) { tick(m, 1); m->ram[a] = v; if (jit_watch[a >> 8]) jit_ram_written(a); return; }
  if (a < 0xc000) { tick(m, 1); if (m->rom_kind[m->romsel] == ROM_RAM) { m->roms[m->romsel][a - 0x8000] = v; jit_slot_written(m->romsel); } return; }
  if (a >= 0xfc00 && a < 0xff00) { io_write(m, a, v); return; }
  tick(m, 1);
}

#define MACH ((machine *)c)
#define RD(a) bus_read(MACH, (a))
#define WR(a, v) bus_write(MACH, (a), (v))
#define IRQ_LINE() (via_irq(&MACH->sysvia) || via_irq(&MACH->uservia))
#define CPU_STEP machine_step
#include "cpu6502_exec.h"

/* For translated code (jit.c): a store at or above &8000 that is not to the I/O pages, which reaches only sideways RAM
 * (1 if translated code went with it); and ADC and SBC in decimal mode, by the interpreter's own code. */
static machine *the_machine;
uint32_t machine_store_high(uint32_t a, uint32_t v) {
  machine *m = the_machine;
  if (a >= 0xc000 || m->rom_kind[m->romsel] != ROM_RAM) return 0;
  m->roms[m->romsel][a - 0x8000] = (uint8_t)v;
  jit_slot_written(m->romsel);
  return 1;
}
uint32_t machine_adc(uint32_t a, uint32_t v, uint32_t p) {
  cpu6502 t = { .a = (uint8_t)a, .p = (uint8_t)p, .variant = CPU_NMOS };
  cpu_adc(&t, (uint8_t)v);
  return t.a | (uint32_t)t.p << 8;
}
uint32_t machine_sbc(uint32_t a, uint32_t v, uint32_t p) {
  cpu6502 t = { .a = (uint8_t)a, .p = (uint8_t)p, .variant = CPU_NMOS };
  cpu_sbc(&t, (uint8_t)v);
  return t.a | (uint32_t)t.p << 8;
}

void machine_init(machine *m) {
  memset(m, 0, sizeof *m);
  the_machine = m;
  memset(empty_page, 0xff, sizeof empty_page);
  m->sysvia.m = m; m->sysvia.which = 0;
  m->uservia.m = m; m->uservia.which = 1;
  m->vid.m = m; m->vid.fb = m->fb;
  m->fdc.m = m; m->fdc.due = NEVER;
  m->test_exit = -1;
  for (int i = 0; i < 4; i++) m->adc_value[i] = 0x8000;
  m->adc_due = NEVER;
  teletext_init();
  machine_page_roms(m);
}

void machine_power_on(machine *m) {
  memset(m->ram, 0, sizeof m->ram);
  memset(m->keys, 0, sizeof m->keys);
  m->now = 0;
  m->romsel = 0; m->latch = 0; m->sysa_out = 0; m->key_irq_line = 0;
  via_reset(&m->sysvia); via_reset(&m->uservia);
  /* The VIAs' input lines start at the levels the machine drives them to, so that the first change is an edge: the
   * keyboard's interrupt (CA2) is low with no key held (it was left high once, and the first key typed was lost). */
  m->sysvia.ca2 = 0;
  video_reset(&m->vid);
  m->adc_status = 0x40; m->adc_due = NEVER;
  fdc_reset(&m->fdc);
  psg_reset(&m->psg);
  machine_page_roms(m);
  machine_due(m);
  jit_flush();
  m->cpu = (cpu6502){ .s = 0xfd, .p = FLAG_I | FLAG_U, .variant = CPU_NMOS, .reset = 1 };
}

void machine_break(machine *m) { m->cpu.reset = 1; }

void machine_run(machine *m, uint64_t until) {
  cpu6502 *c = &m->cpu;
  if (!jit_on) while (m->now < until && m->test_exit < 0) machine_step(c);
  /* With the translator: an instruction that has a translation is run by its block, for as far as the block gets
   * (jit.c says when that is exact), given that no interrupt is wanted and none could be taken; any other is the
   * interpreter's, counted so that code run often is translated. */
  else while (m->now < until && m->test_exit < 0) {
    if (jit_pending) jit_reap();
    if (!(c->reset | c->jammed | c->ip_now | c->nmi_edge) && ((c->p & FLAG_I) || !(via_irq(&m->sysvia) || via_irq(&m->uservia)))) {
      uint32_t *page = jit_map[c->pc >> 8], e = page ? page[c->pc & 0xff] : 0;
      if (e & JIT_HERE) {
        uint64_t limit = m->due < until ? m->due : until;
        if (limit > m->now + JIT_MOST) {
          uint64_t left = limit - m->now;
          jit_budget = left > 0x7fffffff ? 0x7fffffff : (int32_t)left;
          if (((int (*)(int))(uintptr_t)JIT_FN(e))((int)JIT_AT(e))) continue;
        }
      } else if (e != JIT_NEVER) jit_cold(m, c->pc);
    }
    machine_step(c);
  }
  video_catchup(&m->vid, m->now);
  psg_catchup(&m->psg, m->now);
  machine_due(m);
}

uint64_t frame_hash(const uint32_t *fb) {
  uint64_t h = 0xcbf29ce484222325ull;
  for (int i = 0; i < BEEB_W * BEEB_H; i++) {
    uint32_t w = fb[i] & 0xffffff;
    for (int k = 0; k < 3; k++) { h ^= (w >> (8 * k)) & 255; h *= 0x100000001b3ull; }
  }
  return h;
}
