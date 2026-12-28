/* The picture: the 6845 CRTC's counters, as its data sheet has them, and the video ULA's (and, in mode 7, the SAA5050's)
 * conversion of the bytes it fetches into pixels, drawn into the surface as the beam would draw them.
 *
 * The CRTC runs a character at a time (2 MHz in modes 0 to 3, 1 MHz otherwise, by the ULA's control register) from its
 * registers as they stand, so that changes part-way down a frame (a palette or a mode changed from a timer interrupt,
 * a new start address, a vertical rupture) show where they happen. It catches up to the processor's time whenever a
 * register of the CRTC or the ULA is written and at the start of each line (the scheduler's event), so the vertical sync
 * reaches the system VIA's CA1 on time.
 *
 * Where the picture goes: the surface is 640 x 512, 40 microseconds of each line at 16 pixels a microsecond from 15
 * microseconds after the horizontal sync starts, and 256 lines from 32 lines after the vertical sync starts, each line
 * drawn twice. MOS 1.20 puts the first line of every mode 32 lines after the vertical sync starts (R7 35 in the 32-row
 * modes, 28 in the 25-row ones and mode 7), so modes 0 to 6 fill it exactly and mode 7's 250 lines start at its top.
 * (The first build had 256 lines from 40, from R7 34 and 27, not the MOS's 35 and 28, which cut off mode 0's top row.)
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#include "beeb.h"
#include <string.h>

void machine_vsync(machine *m, int active);
uint8_t machine_screen_byte(machine *m, uint16_t addr);

#define H_OFFSET 30                   /* half-microseconds from the horizontal sync to the surface's left edge */
#define V_OFFSET 32                   /* lines from the vertical sync to the surface's top */

static const uint32_t RGB[8] = { 0x000000, 0x0000ff, 0x00ff00, 0x00ffff, 0xff0000, 0xff00ff, 0xffff00, 0xffffff };

void video_reset(video *v) {
  uint32_t *fb = v->fb;
  machine *m = v->m;
  memset(v, 0, sizeof *v);
  v->fb = fb; v->m = m;
  v->at = 0;
  v->due = 2;
  for (int i = 0; i < BEEB_W * BEEB_H; i++) fb[i] = 0;
}

uint8_t video_crtc_read(video *v, int a) {
  if (!(a & 1)) return 0;
  /* Only the cursor and light pen registers read back. */
  if (v->addr >= 14 && v->addr <= 17) return v->reg[v->addr];
  return 0;
}

static const uint8_t REG_MASK[18] = { 0xff, 0xff, 0xff, 0xff, 0x7f, 0x1f, 0x7f, 0x7f, 0xf3, 0x1f, 0x7f, 0x1f, 0x3f, 0xff, 0x3f, 0xff, 0x3f, 0xff };

void video_crtc_write(video *v, int a, uint8_t val) {
  if (!(a & 1)) { v->addr = val & 31; return; }
  if (v->addr < 16) v->reg[v->addr] = val & REG_MASK[v->addr];
}

void video_ula_write(video *v, int a, uint8_t val) {
  if (!(a & 1)) v->ula_ctrl = val;
  else v->palette[val >> 4] = val & 15;
}

static inline int fast(const video *v) { return (v->ula_ctrl & 0x10) != 0; }

/* The screen's wrap-around: what is taken from an address past &7FFF, by the latch's bits 4 (C0) and 5 (C1), so that
 * it comes back to the screen's start: neither 16K (mode 3, from &4000), C0 alone 8K (mode 6, &6000), C1 alone 20K
 * (modes 0 to 2, &3000), both 10K (modes 4 and 5, &5800). These are the bits MOS 1.20 writes for each mode, and each
 * mode's size is the User Guide's; the first build had C0 alone and C1 alone the other way round. */
static const uint16_t WRAP[4] = { 0x4000, 0x2000, 0x5000, 0x2800 };

static inline uint32_t colour(const video *v, int idx) {
  uint8_t p = v->palette[idx];
  int phys = (p & 7) ^ 7;
  if ((p & 8) && (v->ula_ctrl & 1)) phys ^= 7;
  return RGB[phys];
}

static int cursor_start = -100;       /* the character (by its count along the line) the cursor's first segment is on */

/* One character's pixels, from its count along the line (h) and its address. */
static void draw(video *v, int h, uint16_t ma, int disp) {
  int units = fast(v) ? 1 : 2;
  int skew = (v->reg[8] >> 4) & 3;
  int tt = (v->ula_ctrl & 2) != 0;
  int x = (v->hs_time - H_OFFSET + skew * units + (tt ? 2 : 0)) * 8;
  int y = v->vs_line - V_OFFSET;
  int w = units * 8;
  if (y < 0 || y >= BEEB_H / 2 || x <= -w || x >= BEEB_W) return;
  uint32_t *r0 = v->fb + (size_t)(2 * y) * BEEB_W, *r1 = r0 + BEEB_W;
  if (skew == 3) disp = 0;
  if (tt) {
    if (disp && !v->in_adj) {
      uint16_t addr = (ma & 0x2000) ? (uint16_t)(0x7c00 | (ma & 0x3ff)) : (uint16_t)((((ma & 0x1fff) << 3) | (v->sl & 7)) & 0x7fff);
      int dbl = 0;
      teletext_char(r0, r1, x, machine_screen_byte(v->m, addr), v->sl >> ((v->reg[8] & 3) == 3 ? 1 : 0), v->tt_dbl_prev, (v->flash_count & 63) < 48, &dbl);
      if (dbl) v->tt_dbl_this = 1;
    } else {
      for (int i = 0; i < w; i++) if (x + i >= 0 && x + i < BEEB_W) r0[x + i] = r1[x + i] = 0;
      if (!disp) teletext_line_start();
    }
  } else if (disp && !(v->sl & 8)) {
    uint32_t addr = (((uint32_t)ma & 0x1fff) << 3) | (v->sl & 7);
    if (addr & 0x8000) addr -= WRAP[(v->m->latch >> 4) & 3];
    uint8_t b = machine_screen_byte(v->m, (uint16_t)(addr & 0x7fff));
    int cols = 10 << ((v->ula_ctrl >> 2) & 3);
    int ppb = cols / 10 * units;      /* pixels a byte gives */
    int pw = w / (ppb > w ? w : ppb);
    if (pw < 1) pw = 1;
    for (int i = 0; i < w; i += pw) {
      uint32_t c = colour(v, ((b >> 4) & 8) | ((b >> 3) & 4) | ((b >> 2) & 2) | ((b >> 1) & 1));
      b = (uint8_t)((b << 1) | 1);
      for (int j = 0; j < pw; j++) { int xx = x + i + j; if (xx >= 0 && xx < BEEB_W) r0[xx] = r1[xx] = c; }
    }
  } else {
    for (int i = 0; i < w; i++) if (x + i >= 0 && x + i < BEEB_W) r0[x + i] = r1[x + i] = 0;
  }
  /* The cursor: the ULA's segments (its control register's bits 7, 6 and 5: the first, the second, the third and
   * fourth characters from where the CRTC's cursor signal starts), drawn over what is there. */
  int k = h - cursor_start;
  if (k >= 0 && k < 4 && (v->ula_ctrl & (k == 0 ? 0x80 : k == 1 ? 0x40 : 0x20))) {
    for (int i = 0; i < w; i++) if (x + i >= 0 && x + i < BEEB_W) { r0[x + i] ^= 0xffffff; r1[x + i] ^= 0xffffff; }
  }
}

static void new_frame(video *v) {
  v->row = 0; v->adj = 0; v->in_adj = 0;
  v->ma_row = v->ma = (uint16_t)(((v->reg[12] << 8) | v->reg[13]) & 0x3fff);
  v->vdisp = 1;
  if (v->reg[8] & 1) v->odd_field ^= 1; else v->odd_field = 0;
  v->sl = (v->reg[8] & 3) == 3 ? v->odd_field : 0;
  v->tt_dbl_prev = v->tt_dbl_this = 0;
}

static void vsync_start(video *v, int fresh) {
  v->vsync_left = (uint8_t)(v->reg[3] >> 4 ? v->reg[3] >> 4 : 16);
  v->vs_fresh = (uint8_t)fresh;
  v->frames++;
  v->flash_count++;
  v->frame_done = 1;
  machine_vsync(v->m, 1);
}

/* In the interlace modes (R8's bit 0) a frame is two fields of 312.5 lines in the MOS's modes, as the 6845's data sheet
 * has it: the odd field's vertical sync starts half a line late and the field is a line longer, so that a vertical sync
 * comes every 20 ms exactly (312.5 lines of 64 microseconds). The picture's lines are counted from the start of the
 * line the sync starts in, less the extra line, so both fields are drawn in the same place. */
static void row_start(video *v) {
  if (v->row == v->reg[7] && !v->in_adj && v->vsync_left == 0 && !v->vs_delay) {
    v->vs_line = 0;
    v->vs_phase = (uint8_t)((v->reg[8] & 1) && v->odd_field ? v->reg[0] >> 1 : 0);
    if (v->vs_phase) v->vs_delay = 1; else vsync_start(v, 1);
  }
  if (v->row == v->reg[6]) v->vdisp = 0;
}

/* The end of a field's vertical total and adjust (with the odd field's extra line in the interlace modes). */
static void frame_end(video *v) {
  if ((v->reg[8] & 1) && v->odd_field) { v->extra_line = 1; v->vdisp = 0; return; }
  new_frame(v);
  row_start(v);
}

static void end_of_line(video *v) {
  v->hc = 0;
  v->vs_line++;
  int ivm = (v->reg[8] & 3) == 3;
  /* (The odd field's extra line is not counted for the picture's place, which stays the same in both fields.) */
  if (v->extra_line) { v->extra_line = 0; v->vs_line--; new_frame(v); row_start(v); }
  else if (v->in_adj) {
    if (++v->adj >= v->reg[5]) frame_end(v);
  } else if (v->sl >= (ivm ? (v->reg[9] & ~1) : v->reg[9])) {
    /* The end of a character row. */
    int bottom = v->tt_dbl_this && !v->tt_dbl_prev;
    v->tt_dbl_prev = (uint8_t)bottom; v->tt_dbl_this = 0;
    v->sl = ivm ? v->odd_field : 0;
    if (v->row == v->reg[4]) {
      if (v->reg[5]) { v->in_adj = 1; v->adj = 0; v->row++; }
      else frame_end(v);
    } else {
      v->row = (uint8_t)((v->row + 1) & 0x7f);
      v->ma_row = (uint16_t)(v->ma_row + v->reg[1]);
      row_start(v);
    }
  } else {
    v->sl = (uint8_t)(v->sl + (ivm ? 2 : 1));
  }
  v->ma = v->ma_row;
  teletext_line_start();
}

/* One character clock. */
static void char_clock(video *v) {
  int units = fast(v) ? 1 : 2;
  if (v->hc == v->reg[2]) { v->hs_time = 0; v->hsync_left = v->reg[3] & 15; }
  /* The vertical sync, counted in lines from the point in the line it started at. */
  if (v->hc == v->vs_phase) {
    if (v->vs_delay) { v->vs_delay = 0; vsync_start(v, 0); }
    else if (v->vs_fresh) v->vs_fresh = 0;
    else if (v->vsync_left && --v->vsync_left == 0) machine_vsync(v->m, 0);
  }
  int disp = v->hc < v->reg[1] && v->vdisp;
  uint16_t ma = (uint16_t)(v->ma_row + v->hc);
  /* The CRTC's cursor signal: at the cursor's address, on the lines it covers, when blinking lets it, delayed by
   * the cursor skew (less the display's, which the drawing applies). */
  if (disp && ma == (uint16_t)(((v->reg[14] << 8) | v->reg[15]) & 0x3fff)) {
    int cskew = (v->reg[8] >> 6) & 3, dskew = (v->reg[8] >> 4) & 3;
    int start = v->reg[10] & 31, end = v->reg[11], blink = (v->reg[10] >> 5) & 3;
    int line = (v->reg[8] & 3) == 3 ? v->sl >> 1 : v->sl;
    int on = blink == 0 || (blink == 2 && (v->frames & 8)) || (blink == 3 && (v->frames & 16));
    if (cskew != 3 && on && line >= start && line <= end) cursor_start = v->hc + cskew - (dskew == 3 ? 0 : dskew);
  }
  draw(v, v->hc, ma, disp);
  v->hs_time += units;
  if (v->hc == v->reg[0]) { end_of_line(v); cursor_start = -100; }
  else v->hc++;
}

/* A run of characters at which the CRTC does nothing but count (no sync starts or is counted, no line ends, no cursor),
 * done at once: most of every line. What char_clock and draw would have done for each, pixel for pixel: a line outside
 * the surface is only counted; a line of a graphics mode takes each byte's pixels from a table made for the ULA's control
 * register and palette as they stand. Teletext's lines inside the surface are left to char_clock. */
static uint32_t pix[256][16];
static uint8_t pix_ctrl, pix_pal[16], pix_made;

static void pix_make(const video *v) {
  int units = fast(v) ? 1 : 2, w = units * 8;
  int cols = 10 << ((v->ula_ctrl >> 2) & 3);
  int ppb = cols / 10 * units;
  int pw = w / (ppb > w ? w : ppb);
  if (pw < 1) pw = 1;
  for (int byte = 0; byte < 256; byte++) {
    uint8_t b = (uint8_t)byte;
    for (int i = 0; i < w; i += pw) {
      uint32_t c = colour(v, ((b >> 4) & 8) | ((b >> 3) & 4) | ((b >> 2) & 2) | ((b >> 1) & 1));
      b = (uint8_t)((b << 1) | 1);
      for (int j = 0; j < pw && i + j < 16; j++) pix[byte][i + j] = c;
    }
  }
  pix_ctrl = v->ula_ctrl; memcpy(pix_pal, v->palette, 16); pix_made = 1;
}

/* How many characters from the one the counters are at, of at most `most`, can be done so. */
static int plain(const video *v, uint64_t most) {
  if (cursor_start != -100) return 0;
  int y = v->vs_line - V_OFFSET, shown = y >= 0 && y < BEEB_H / 2;
  if (shown && (v->ula_ctrl & 2)) return 0;
  int hc = v->hc, stop = 255;
  if (v->reg[0] >= hc && v->reg[0] < stop) stop = v->reg[0];
  if (v->reg[2] >= hc && v->reg[2] < stop) stop = v->reg[2];
  if (v->vs_phase >= hc && v->vs_phase < stop) stop = v->vs_phase;
  if (shown) {
    /* (The cursor's character, by its address along this row: char_clock looks at it.) */
    uint16_t cur = (uint16_t)(((v->reg[14] << 8) | v->reg[15]) & 0x3fff), col = (uint16_t)(cur - v->ma_row);
    if (col >= hc && col < stop) stop = col;
  }
  int n = stop - hc;
  return (uint64_t)n > most ? (int)most : n;
}

static void span(video *v, int n) {
  int units = fast(v) ? 1 : 2, w = units * 8;
  int y = v->vs_line - V_OFFSET;
  if (y >= 0 && y < BEEB_H / 2) {
    int skew = (v->reg[8] >> 4) & 3;
    int x = (v->hs_time - H_OFFSET + skew * units) * 8;
    uint32_t *r0 = v->fb + (size_t)(2 * y) * BEEB_W, *r1 = r0 + BEEB_W;
    if (!pix_made || pix_ctrl != v->ula_ctrl || memcmp(pix_pal, v->palette, 16)) pix_make(v);
    const uint8_t *ram = v->m->ram;
    uint32_t wrap = WRAP[(v->m->latch >> 4) & 3], row = v->ma_row, sl = v->sl & 7;
    /* (The characters of the row that are lit: up to the CRTC's displayed count, on a line that has any.) */
    int lit_to = v->vdisp && skew != 3 && !(v->sl & 8) ? v->reg[1] : 0;
    for (int k = 0, hc = v->hc; k < n; k++, hc++, x += w) {
      if (x <= -w || x >= BEEB_W) continue;
      int whole = x >= 0 && x + w <= BEEB_W;
      if (hc < lit_to) {
        uint32_t addr = (((row + (uint32_t)hc) & 0x1fff) << 3) | sl;
        if (addr & 0x8000) addr -= wrap;
        const uint32_t *src = pix[ram[addr & 0x7fff]];
        if (whole && w == 8) { memcpy(r0 + x, src, 32); memcpy(r1 + x, src, 32); }
        else if (whole) { memcpy(r0 + x, src, 64); memcpy(r1 + x, src, 64); }
        else for (int i = 0; i < w; i++) { if (x + i >= 0 && x + i < BEEB_W) r0[x + i] = r1[x + i] = src[i]; }
      } else if (whole && w == 8) { memset(r0 + x, 0, 32); memset(r1 + x, 0, 32); }
      else if (whole) { memset(r0 + x, 0, 64); memset(r1 + x, 0, 64); }
      else for (int i = 0; i < w; i++) { if (x + i >= 0 && x + i < BEEB_W) r0[x + i] = r1[x + i] = 0; }
    }
  }
  v->hs_time += n * units;
  v->hc = (uint8_t)(v->hc + n);
}

/* VIDEO_PLAIN=0 in a build's flags leaves every character to char_clock, as the first builds did (for comparing). */
#ifndef VIDEO_PLAIN
#define VIDEO_PLAIN 1
#endif

void video_catchup(video *v, uint64_t now) {
  for (;;) {
    int clk = fast(v) ? 1 : 2;
    if (v->at + (uint64_t)clk > now) break;
    int n = VIDEO_PLAIN ? plain(v, (now - v->at) / (uint64_t)clk) : 0;
    if (n > 0) { span(v, n); v->at += (uint64_t)n * (uint64_t)clk; continue; }
    char_clock(v);
    v->at += (uint64_t)clk;
  }
  int clk = fast(v) ? 1 : 2;
  int last = v->reg[0];
  if (v->vs_phase && (v->vs_delay || v->vsync_left) && v->hc <= v->vs_phase) last = v->vs_phase;
  v->due = v->at + (uint64_t)(last >= v->hc ? last + 1 - v->hc : 1) * (uint64_t)clk;
  if (v->due <= now) v->due = now + 1;
}
