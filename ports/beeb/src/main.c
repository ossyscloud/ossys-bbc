/* beeb: a BBC Micro Model B in a window, with the user's own ROMs.
 *
 *   beeb [-noboot|-boot] [-roms <dir>] [-wp] [-drive1 <image>] [image]
 *
 * The ROMs are looked for in the folder -roms names, else BBC_ROMS, else ROMS_DEFAULT_DIR (roms.c), and known by their
 * contents. Without a MOS the window shows a teletext page saying what is wanted and where to put it; from a shell
 * with no desktop beeb prints the same and ends with status 1. The machine runs at 50 frames a second, paced by the
 * clock; it ends when its window is closed. An image (.ssd or .dsd) goes in drive 0 (a .dsd's second side is drive 2),
 * and -drive1 puts one in drive 1; with -boot (the default when an image is given) the machine starts with Shift held,
 * as Shift-Break, so the DFS boots the disc by its catalogue's option; -wp puts the images in write-protected.
 *
 * For the tests (built natively, with no window, or in OSSys):
 *   -mos <file>       a 16K MOS of the test's own in place of the user's ROMs (nothing else is loaded)
 *   -rom <n>:<file>   a sideways ROM of the test's own in slot n
 *   -test             the debug port at &FCE0 (a byte written there is printed; &FCE1 prints the next frame's hash;
 *                     &FCE2 ends the run with the status written)
 *   -frames <n>       stop after n frames' time (with no window, the default is to run until the test port ends it)
 *   -hold <key>       hold a BBC key (its internal number, in hexadecimal) from the start
 *   -shot <prefix>    write each frame whose hash is printed as <prefix>-<n>.png; and, with no MOS, the ROMs page
 *   -type <text>      type text at the keyboard from 3 seconds in ("\r" or a newline is Return), each key held 60 ms
 *   -screen           at the end, print the text of a mode 7 screen
 *   -script <file>    do what the file says, frame by frame (script.c)
 *   -apart <dir>      keep the changes to discs that cannot be written in dir, not the usual place (disc.c)
 *   --cputest <file>, --dormann <file>   the 6502 test suites (cputest.c)
 *   --sha1 <file>     the SHA-1 of a file, as the ROM table uses
 *   -list             say what the ROMs folder holds and what the machine would be fitted with, then end
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#include "beeb.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static machine M;

static int64_t now_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void usage(void) {
  fprintf(stderr, "usage: beeb [-noboot|-boot] [-roms <dir>] [-wp] [-drive1 <image>] [image], or beeb -list [-roms <dir>]\n");
}

/* ---- the page shown when the ROMs are not there ---- */

typedef struct { uint8_t b[25 * 40]; int row; } page_t;

static void page_line(page_t *p, uint8_t colour, const char *text) {
  if (p->row >= 25) return;
  uint8_t *r = p->b + p->row * 40;
  memset(r, ' ', 40);
  r[0] = colour;
  for (int i = 0; text[i] && i < 39; i++) r[1 + i] = (uint8_t)text[i];
  p->row++;
}

/* Text wrapped into lines of 38 characters, breaking at spaces (or, in a word longer than a line, after a '/'). */
static void page_text(page_t *p, uint8_t colour, const char *text) {
  const char *s = text;
  while (*s && p->row < 25) {
    while (*s == ' ') s++;
    size_t len = strlen(s);
    if (len <= 38) { page_line(p, colour, s); return; }
    size_t cut = 38;
    while (cut > 0 && s[cut] != ' ') cut--;
    if (cut == 0) { cut = 38; while (cut > 0 && s[cut - 1] != '/') cut--; if (cut == 0) cut = 38; }
    char line[40];
    memcpy(line, s, cut); line[cut] = 0;
    page_line(p, colour, line);
    s += cut;
  }
}

static void roms_page(page_t *p, const rom_set *s) {
  memset(p, 0, sizeof *p);
  memset(p->b, ' ', sizeof p->b);
  /* The title, double height, in yellow on blue. */
  for (int k = 0; k < 2; k++) {
    uint8_t *r = p->b + k * 40;
    r[0] = 0x04; r[1] = 0x1d; r[2] = 0x0d; r[3] = 0x03;
    memcpy(r + 5, "BBC Micro: ROMs needed", 22);
  }
  p->row = 3;
  page_text(p, 0x07, "Put OS 1.20 and BASIC II, and a DFS to read discs, in");
  page_text(p, 0x06, s->dir);
  page_text(p, 0x07, "Any file names will do: they are known by their contents. Then start BBC Micro again.");
  p->row++;
  page_line(p, 0x02, s->n ? "Found there:" : "Nothing usable found there yet.");
  for (int i = 0; i < s->n && p->row < 24; i++) {
    char line[80];
    const rom_found *f = &s->f[i];
    const char *leaf = strrchr(f->path, '/');
    leaf = leaf ? leaf + 1 : f->path;
    if (f->kind == ROMK_UNKNOWN || f->kind == ROMK_LANGUAGE) snprintf(line, sizeof line, " %s: a sideways ROM", leaf);
    else snprintf(line, sizeof line, " %s: %s%s", leaf, f->name, f->supported ? "" : " (not yet)");
    page_text(p, 0x07, line);
  }
}

static void roms_report(const rom_set *s, FILE *to) {
  fprintf(to, "BBC Micro: ROMs needed. Put OS 1.20 and BASIC II, and a DFS to read discs, in %s.\n", s->dir);
  fprintf(to, "Any file names will do: they are known by their contents.\n");
  if (!s->n) fprintf(to, "Nothing usable found there yet.\n");
  for (int i = 0; i < s->n; i++)
    fprintf(to, "  %s: %s%s\n", s->f[i].path, s->f[i].kind == ROMK_UNKNOWN || s->f[i].kind == ROMK_LANGUAGE ? "a sideways ROM" : s->f[i].name,
            s->f[i].supported ? "" : " (not supported yet)");
}

/* ---- the window's loop ---- */

/* The text of a mode 7 screen: 25 lines of 40 from the CRTC's start address, control codes as spaces. */
void print_screen(machine *m) {
  uint16_t ma = (uint16_t)((m->vid.reg[12] << 8) | m->vid.reg[13]);
  for (int row = 0; row < 25; row++) {
    char line[41];
    for (int col = 0; col < 40; col++) {
      uint8_t c = m->ram[0x7c00 | ((ma + row * 40 + col) & 0x3ff)] & 0x7f;
      line[col] = c < 0x20 || c == 0x7f ? ' ' : (char)c;
    }
    int end = 40;
    while (end > 0 && line[end - 1] == ' ') end--;
    line[end] = 0;
    printf("|%s\n", line);
  }
}

static void handle(machine *m, const win_event *e, int nev, int keymode, int *closed) {
  for (int i = 0; i < nev; i++) {
    switch (e[i].kind) {
    case WIN_KEY_DOWN:
      if (keys_break(e[i].code, e[i].key, e[i].mods)) machine_break(m);
      else keys_down(m, e[i].code, e[i].key, e[i].mods, keymode);
      break;
    case WIN_KEY_UP: keys_up(m, e[i].code); break;
    case WIN_FOCUS_OUT: keys_release_all(m); break;
    case WIN_CLOSED: *closed = 1; break;
    }
  }
}

int main(int argc, char **argv) {
  const char *roms_arg = NULL, *mos = NULL, *shot = NULL, *image = NULL, *type = NULL, *script = NULL, *image1 = NULL;
  int screen = 0, boot = -1, protect = 0, list = 0;
  const char *rom_arg[16] = { 0 };
  int test = 0, hold[8], nhold = 0;
  long frames = -1;
  for (int i = 1; i < argc; i++) {
    const char *a = argv[i];
    const char *next = i + 1 < argc ? argv[i + 1] : NULL;
    if (!strcmp(a, "--cputest") && next) return cputest_run(next);
    if (!strcmp(a, "--dormann") && next) return cputest_dormann(next);
    if (!strcmp(a, "--sha1") && next) {
      static uint8_t buf[1 << 20];
      size_t n; uint8_t d[20];
      if (load_file(next, buf, sizeof buf, &n)) { perror(next); return 2; }
      sha1(buf, n, d);
      for (int k = 0; k < 20; k++) printf("%02x", d[k]);
      printf("\n");
      return 0;
    }
    if (!strcmp(a, "-roms") && next) { roms_arg = next; i++; }
    else if (!strcmp(a, "-mos") && next) { mos = next; i++; }
    else if (!strcmp(a, "-rom") && next) {
      int slot = atoi(next);
      const char *colon = strchr(next, ':');
      if (slot < 0 || slot > 15 || !colon) { usage(); return 2; }
      rom_arg[slot] = colon + 1; i++;
    }
    else if (!strcmp(a, "-test")) test = 1;
    else if (!strcmp(a, "-frames") && next) { frames = atol(next); i++; }
    else if (!strcmp(a, "-hold") && next) { if (nhold < 8) hold[nhold++] = (int)strtol(next, NULL, 16); i++; }
    else if (!strcmp(a, "-shot") && next) { shot = next; i++; }
    else if (!strcmp(a, "-type") && next) { type = next; i++; }
    else if (!strcmp(a, "-screen")) screen = 1;
    else if (!strcmp(a, "-script") && next) { script = next; i++; }
    else if (!strcmp(a, "-boot")) boot = 1;
    else if (!strcmp(a, "-noboot")) boot = 0;
    else if (!strcmp(a, "-wp")) protect = 1;
    else if (!strcmp(a, "-list")) list = 1;
    else if (!strcmp(a, "-drive1") && next) { image1 = next; i++; }
    else if (!strcmp(a, "-apart") && next) { discs_apart_dir = next; i++; }
    else if (a[0] == '-') { usage(); return 2; }
    else image = a;
  }

  machine *m = &M;
  machine_init(m);
  m->test_port = test;
  m->shot = shot;

  rom_set set;
  memset(&set, 0, sizeof set);
  int have_mos;
  if (mos) {
    size_t n;
    have_mos = !load_file(mos, m->mos, sizeof m->mos, &n) && n == sizeof m->mos;
    if (!have_mos) { fprintf(stderr, "beeb: %s: not a 16K MOS\n", mos); return 2; }
  } else {
    roms_scan(&set, roms_dir(roms_arg));
    if (list) { roms_list(&set, stdout); return 0; }
    have_mos = set.mos >= 0 && !roms_load(m, &set);
  }
  for (int slot = 0; slot < 16; slot++) {
    if (!rom_arg[slot]) continue;
    size_t n;
    if (load_file(rom_arg[slot], m->roms[slot], 0x4000, &n) || (n != 0x2000 && n != 0x4000)) { fprintf(stderr, "beeb: %s: not a ROM\n", rom_arg[slot]); return 2; }
    if (n == 0x2000) memcpy(m->roms[slot] + 0x2000, m->roms[slot], 0x2000);
    m->rom_kind[slot] = ROM_ROM;
  }
  machine_page_roms(m);

  int windowed = win_open(have_mos ? "Model B" : "ROMs needed") == 0;
  if (!have_mos) {
    if (shot) {
      page_t p;
      roms_page(&p, &set);
      teletext_page(m->fb, p.b, 1);
      char path[600];
      snprintf(path, sizeof path, "%s-roms.png", shot);
      png_write(path, m->fb, BEEB_W, BEEB_H);
      printf("frame %016llx\n", (unsigned long long)frame_hash(m->fb));
    }
    if (!windowed) { roms_report(&set, stderr); return 1; }
    page_t p;
    roms_page(&p, &set);
    teletext_page(m->fb, p.b, 1);
    win_present(m->fb);
    for (;;) {
      win_event ev[16];
      int closed = 0, n = win_poll(1000, ev, 16);
      for (int i = 0; i < n; i++) if (ev[i].kind == WIN_CLOSED) closed = 1;
      if (closed || !win_is_open()) return 0;
    }
  }
  if (image && disc_insert(0, image, protect)) image = NULL;
  if (image1) disc_insert(1, image1, protect);
  if ((image || image1) && !mos && set.dfs < 0)
    fprintf(stderr, "beeb: no disc filing system ROM, so the disc cannot be read: add Acorn's DFS (DNFS 1.20 or DFS 0.90) to %s\n", set.dir);
  atexit(discs_flush_all);
  if (boot < 0) boot = image != NULL;
  if (script && script_load(script)) { perror(script); return 2; }
  if (!windowed && frames < 0 && !test && !script) { fprintf(stderr, "beeb: there is no desktop to show the machine on\n"); return 1; }

  machine_power_on(m);
  for (int i = 0; i < nhold; i++) machine_key(m, hold[i], 1);
  /* Shift-Break: Shift held from the start until the MOS has looked (0.6 seconds), as a person holds it. */
  if (boot) machine_key(m, 0x00, 1);
  int64_t deadline = now_ms();
  size_t typed = 0;
  for (long f = 0; frames < 0 || f < frames; f++) {
    if (type && f >= 150 && type[typed] && (f - 150) % 6 == 0) {
      char key[2] = { type[typed] == '\n' ? '\r' : type[typed], 0 };
      if (key[0] == '\\' && type[typed + 1] == 'r') { key[0] = '\r'; typed++; }
      keys_type(m, key[0], 1);
      typed++;
    } else if (type && f >= 150 && (f - 150) % 6 == 3) keys_type(m, 0, 0);
    if (script && script_frame(m, f)) break;
    if (boot && f == 30) machine_key(m, 0x00, 0);
    machine_run(m, m->now + CYCLES_PER_FRAME);
    keys_tick(m);
    discs_tick(m->now);
    if (m->test_exit >= 0) { fflush(stdout); return m->test_exit; }
    if (!windowed) continue;
    win_present(m->fb);
    m->vid.frame_done = 0;
    deadline += 20;
    int64_t t = now_ms();
    if (t - deadline > 200) deadline = t;      /* far behind (the tab slept): start again from now */
    int closed = 0;
    do {
      win_event ev[32];
      int wait = (int)(deadline - now_ms());
      int n = win_poll(wait > 0 ? wait : 0, ev, 32);
      handle(m, ev, n, KEYS_LOGICAL, &closed);
      if (closed || !win_is_open()) return 0;
    } while (now_ms() < deadline);
  }
  if (screen) print_screen(m);
  fflush(stdout);
  return 0;
}
