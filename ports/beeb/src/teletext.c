/* Mode 7: the SAA5050 teletext character generator. Its control codes (colours, graphics, flashing, double height,
 * concealing, held graphics, separated graphics, backgrounds) with their set-at and set-after timing, as the data sheet
 * gives them, and its characters drawn with the chip's character rounding.
 *
 * Each character is drawn 16 pixels wide and 20 high (two surface rows for each of its ten lines), straight from the
 * rounded 12 by 20 half-dot matrix by area sampling: a mode 7 character is 12 half-dots in the time a mode 0 character
 * takes 16 pixels, so strokes that straddle a pixel get a grey edge rather than uneven widths. The tables are made once
 * at start from saa5050.c's matrices.
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#include "beeb.h"
#include <string.h>

extern const uint8_t SAA5050[96][9];

static uint8_t alpha[96][20][16];
static uint8_t mosaic[2][64][20][16];
static int made;

static void rasterise(const uint8_t hd[20][12], uint8_t out[20][16]) {
  for (int r = 0; r < 20; r++)
    for (int j = 0; j < 16; j++) {
      /* Pixel j covers half-dots [0.75 j, 0.75 (j + 1)): in quarters, [3 j, 3 j + 3). */
      int lit = 0;
      for (int q = 3 * j; q < 3 * j + 3; q++) lit += hd[r][q / 4];
      out[r][j] = (uint8_t)((lit * 255 + 1) / 3);
    }
}

void teletext_init(void) {
  if (made) return;
  made = 1;
  for (int ch = 0; ch < 96; ch++) {
    uint8_t dot[10][6] = { { 0 } };
    for (int r = 1; r < 10; r++)
      for (int c = 1; c < 6; c++) dot[r][c] = (SAA5050[ch][r - 1] >> (5 - c)) & 1;
    uint8_t hd[20][12];
    for (int r = 0; r < 20; r++)
      for (int c = 0; c < 12; c++) hd[r][c] = dot[r / 2][c / 2];
    /* Character rounding: where a 2 x 2 clump holds a diagonal and nothing else, a half-dot either side of the step. */
    for (int r = 0; r < 9; r++)
      for (int c = 0; c < 5; c++) {
        int a = dot[r][c], b = dot[r][c + 1], d = dot[r + 1][c], e = dot[r + 1][c + 1];
        if (b && d && !a && !e) { hd[2 * r + 1][2 * c + 1] = 1; hd[2 * r + 2][2 * c + 2] = 1; }
        if (a && e && !b && !d) { hd[2 * r + 1][2 * c + 2] = 1; hd[2 * r + 2][2 * c + 1] = 1; }
      }
    rasterise(hd, alpha[ch]);
  }
  /* The mosaics: six cells, two across and three down (6, 8 and 6 lines of the 20), bits 0 and 1 the top pair, 2 and 3
   * the middle, 4 and 6 the bottom; separated, each cell loses its left two half-dots and its bottom two lines. */
  for (int sep = 0; sep < 2; sep++)
    for (int m = 0; m < 64; m++) {
      int bits = (m & 0x1f) | ((m & 0x20) << 1);
      uint8_t hd[20][12];
      memset(hd, 0, sizeof hd);
      static const int top[3] = { 0, 6, 14 }, bot[3] = { 6, 14, 20 };
      static const int bit[3][2] = { { 1, 2 }, { 4, 8 }, { 16, 64 } };
      for (int band = 0; band < 3; band++)
        for (int side = 0; side < 2; side++) {
          if (!(bits & bit[band][side])) continue;
          int r1 = bot[band] - (sep ? 2 : 0), c0 = side * 6 + (sep ? 2 : 0), c1 = side * 6 + 6;
          for (int r = top[band]; r < r1; r++)
            for (int c = c0; c < c1; c++) hd[r][c] = 1;
        }
      rasterise(hd, mosaic[sep][m]);
    }
}

static const uint32_t TT_RGB[8] = { 0x000000, 0x0000ff, 0x00ff00, 0x00ffff, 0xff0000, 0xff00ff, 0xffff00, 0xffffff };

/* The chip's state along a line. */
static struct {
  int fg, bg, graphics, separated, hold, flash, dbl, conceal;
  int held, held_sep;                 /* the last mosaic shown, for held graphics, and whether it was separated */
} st;

void teletext_line_start(void) {
  st.fg = 7; st.bg = 0; st.graphics = 0; st.separated = 0; st.hold = 0; st.flash = 0; st.dbl = 0; st.conceal = 0;
  st.held = 0x20; st.held_sep = 0;
}

static inline uint32_t blend(uint32_t bg, uint32_t fg, int a) {
  if (a == 0) return bg;
  if (a == 255) return fg;
  uint32_t r = 0;
  for (int sh = 0; sh < 24; sh += 8) {
    int b = (int)((bg >> sh) & 255), f = (int)((fg >> sh) & 255);
    r |= (uint32_t)(b + (f - b) * a / 255) << sh;
  }
  return r;
}

static void put(uint32_t *row, int x, const uint8_t *a, uint32_t fg, uint32_t bg) {
  for (int i = 0; i < 16; i++) {
    int xx = x + i;
    if (xx >= 0 && xx < BEEB_W) row[xx] = a ? blend(bg, fg, a[i]) : bg;
  }
}

void teletext_char(uint32_t *row0, uint32_t *row1, int x, uint8_t code, int s, int dbl_bottom_row, int flash_on, int *dbl_seen) {
  code &= 0x7f;
  int shown = code, graphic_shown = 0, sep_shown = st.separated;
  if (code < 0x20) {
    /* Set-at codes act on this cell. */
    switch (code) {
    case 0x09: st.flash = 0; break;
    case 0x0c: if (st.dbl) st.held = 0x20; st.dbl = 0; break;
    case 0x18: st.conceal = 1; break;
    case 0x19: st.separated = 0; break;
    case 0x1a: st.separated = 1; break;
    case 0x1c: st.bg = 0; break;
    case 0x1d: st.bg = st.fg; break;
    case 0x1e: st.hold = 1; break;
    }
    if (st.hold && st.graphics) { shown = st.held; graphic_shown = 1; sep_shown = st.held_sep; }
    else shown = 0x20;
  } else if (st.graphics && (code & 0x20)) {
    graphic_shown = 1;
    st.held = code; st.held_sep = st.separated;
  }
  /* Draw. */
  uint32_t fg = TT_RGB[st.fg], bg = TT_RGB[st.bg];
  int blank = (st.flash && !flash_on) || st.conceal || shown == 0x20;
  if (st.dbl) *dbl_seen = 1;
  if (dbl_bottom_row && !st.dbl) blank = 1;
  const uint8_t (*glyph)[16] = graphic_shown ? mosaic[sep_shown][(shown & 0x1f) | ((shown & 0x40) >> 1)] : alpha[(shown - 0x20) & 0x7f];
  int g0, g1;
  if (st.dbl) { g0 = g1 = (dbl_bottom_row ? 10 : 0) + s; }
  else { g0 = 2 * s; g1 = 2 * s + 1; }
  if (g0 > 19) g0 = 19;
  if (g1 > 19) g1 = 19;
  put(row0, x, blank ? 0 : glyph[g0], fg, bg);
  put(row1, x, blank ? 0 : glyph[g1], fg, bg);
  /* Set-after codes act from the next cell. */
  if (code < 0x20) {
    if (code >= 0x01 && code <= 0x07) { if (st.graphics) st.held = 0x20; st.fg = code; st.graphics = 0; st.conceal = 0; }
    else if (code >= 0x11 && code <= 0x17) { if (!st.graphics) st.held = 0x20; st.fg = code - 0x10; st.graphics = 1; st.conceal = 0; }
    else if (code == 0x08) st.flash = 1;
    else if (code == 0x0d) { if (!st.dbl) st.held = 0x20; st.dbl = 1; *dbl_seen = 1; }
    else if (code == 0x1f) st.hold = 0;
  }
}

void teletext_page(uint32_t *fb, const uint8_t *page, int flash_on) {
  teletext_init();
  for (int i = 0; i < BEEB_W * BEEB_H; i++) fb[i] = 0;
  int bottom = 0;
  for (int row = 0; row < 25; row++) {
    int seen = 0;
    for (int s = 0; s < 10; s++) {
      int y = row * 10 + s;               /* where the MOS's mode 7 puts it: at the top */
      uint32_t *r0 = fb + (size_t)(2 * y) * BEEB_W;
      teletext_line_start();
      for (int col = 0; col < 40; col++) teletext_char(r0, r0 + BEEB_W, col * 16, page[row * 40 + col], s, bottom, flash_on, &seen);
    }
    bottom = seen && !bottom;
  }
}
