/* The SN76489 sound generator, as its data sheet describes it: three square-wave tone channels with 10-bit dividers, a
 * noise channel (a 15-bit shift register, periodic or white, clocked at one of three rates or by tone channel 2), and a
 * 4-bit attenuator on each channel in 2 dB steps (15 is off). The Model B feeds it 4 MHz, which the chip divides by 16:
 * its counters run at 250 kHz, so a tone of divider N is 250000 / (2N) Hz (N = 0 counts 1024). It is written only, the
 * byte on the system VIA's port A (the slow data bus) latched when the addressable latch's bit 0 (sound write enable,
 * active low) falls (machine.c).
 *
 * Bytes: 1 c c t d d d d latches register (c the channel, t 1 for its attenuator, 0 for its tone or the noise control)
 * and sets its low four bits; 0 x d d d d d d sets a latched tone's upper six bits (or, for the attenuator or the noise,
 * its four bits again). Writing the noise control restarts the shift register.
 *
 * The chip's output is unipolar (each channel is off or at its level), so a divider of 1, too fast to hear, gives half
 * the level as a steady voltage, which is how programs play samples through the attenuator; that falls out of the
 * model with no special case. The output is made at 31250 samples a second, each the mean of 8 of the chip's ticks
 * (64 processor cycles), with the steady part taken away by a high-pass filter as the BBC's coupling capacitor does.
 * Like every device here it is not ticked with the processor: it catches up when written and at the end of each slice.
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#include "beeb.h"
#include <string.h>

/* Each channel's level by its attenuation, 2 dB a step, 15 silent; four channels at full add up to 65532. */
static const uint16_t LEVEL[16] = { 16383, 13014, 10337, 8211, 6522, 5181, 4115, 3269, 2597, 2063, 1638, 1301, 1034, 821, 652, 0 };

void psg_reset(psg *p) {
  memset(p, 0, sizeof *p);
  for (int i = 0; i < 4; i++) { p->vol[i] = 15; p->count[i] = 1; }
  p->lfsr = 0x4000;
}

static void noise_shift(psg *p) {
  int fb = (p->noise & 4) ? ((p->lfsr ^ (p->lfsr >> 1)) & 1) : (p->lfsr & 1);
  p->lfsr = (uint16_t)((p->lfsr >> 1) | (fb << 14));
  p->out[3] = p->lfsr & 1;
}

/* One tick of the chip's 250 kHz clock. */
static inline void tick(psg *p) {
  for (int c = 0; c < 3; c++) {
    if (--p->count[c] == 0) {
      p->count[c] = p->tone[c] ? p->tone[c] : 1024;
      p->out[c] ^= 1;
      if (c == 2 && (p->noise & 3) == 3 && p->out[2]) noise_shift(p);
    }
  }
  if ((p->noise & 3) != 3 && --p->count[3] == 0) {
    p->count[3] = (uint16_t)(16 << (p->noise & 3));
    p->noise_flip ^= 1;
    if (p->noise_flip) noise_shift(p);
  }
}

void psg_catchup(psg *p, uint64_t now) {
  while (p->at + 8 <= now) {
    p->at += 8;
    tick(p);
    p->acc += (uint32_t)(p->out[0] * LEVEL[p->vol[0]] + p->out[1] * LEVEL[p->vol[1]] + p->out[2] * LEVEL[p->vol[2]] + p->out[3] * LEVEL[p->vol[3]]);
    if (++p->nacc == 8) {
      /* The sample: the mean of the eight ticks, its steady part filtered out (a pole at about 5 Hz). */
      int32_t x = (int32_t)(p->acc / 8);
      p->hp += ((int64_t)(x - p->last) << 16) - (p->hp >> 10);
      p->last = x;
      int64_t y = p->hp >> 16;
      p->acc = 0; p->nacc = 0;
      if (p->nbuf < PSG_BUF) p->buf[p->nbuf++] = (int16_t)(y > 32767 ? 32767 : y < -32768 ? -32768 : y);
    }
  }
}

void psg_write(psg *p, uint8_t b, uint64_t now) {
  psg_catchup(p, now);
  int reg;
  if (b & 0x80) {
    reg = p->latched = (b >> 4) & 7;
    int c = reg >> 1;
    if (reg & 1) p->vol[c] = b & 15;
    else if (c < 3) p->tone[c] = (uint16_t)((p->tone[c] & 0x3f0) | (b & 15));
    else { p->noise = b & 7; p->lfsr = 0x4000; }
  } else {
    reg = p->latched;
    int c = reg >> 1;
    if (reg & 1) p->vol[c] = b & 15;
    else if (c < 3) p->tone[c] = (uint16_t)((p->tone[c] & 15) | ((b & 0x3f) << 4));
    else { p->noise = b & 7; p->lfsr = 0x4000; }
  }
}

int psg_take(psg *p, int16_t *out, int max) {
  int n = p->nbuf < max ? p->nbuf : max;
  memcpy(out, p->buf, sizeof out[0] * (size_t)n);
  memmove(p->buf, p->buf + n, sizeof out[0] * (size_t)(p->nbuf - n));
  p->nbuf -= n;
  return n;
}
