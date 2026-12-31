/* beeb: a BBC Micro Model B in a window, with the user's own ROMs.
 *
 *   beeb [-noboot|-boot] [-roms <dir>] [-wp] [-drive1 <image>] [-state <file>] [-opt <name>=<value>] [image]
 *
 * The ROMs are looked for in the folder -roms names, else BBC_ROMS, else ROMS_DEFAULT_DIR (roms.c), and known by their
 * contents. Without a MOS the window shows a teletext page saying what is wanted and where to put it; from a shell
 * with no desktop beeb prints the same and ends with status 1. The machine runs at 50 frames a second, paced by the
 * clock; it ends when its window is closed. An image (.ssd or .dsd) goes in drive 0 (a .dsd's second side is drive 2),
 * and -drive1 puts one in drive 1; with -boot (the default when an image is given) the machine starts with Shift held,
 * as Shift-Break, so the DFS boots the disc by its catalogue's option; -wp puts the images in write-protected.
 *
 * The sound goes to /dev/dsp (audio.c), whose small buffer paces the machine; without it the clock does. The menu,
 * drops and the title are menu.c's. The settings are Configure ▸ BBC Micro's (personalities.bbc.*: dfs, roms, mode,
 * boot, keys, translate), read at the start; -opt name=value gives one in their place. translate, "off" to
 * interpret every instruction, is the translator's (jit.c: the 6502 code run most made WebAssembly); BEEB_TRANSLATE=0
 * or 1 in the environment comes before both. The machine pauses, silent, while its
 * window cannot be seen. -state starts from a state saved by the menu's Save state; a machine keeps its own state in
 * /tmp/beeb and comes back from it when started again after a suspended session (state.c).
 *
 * For the tests (built natively, with no window, or in OSSys):
 *   -mos <file>       a 16K MOS of the test's own in place of the user's ROMs (nothing else is loaded)
 *   -rom <n>:<file>   a sideways ROM of the test's own in slot n
 *   -nowindow         no window and no sound in OSSys either, the machine run as fast as it will go
 *   -bench            at the end, what the translator did and the emulated speed of the whole run
 *   -dump             at the end, the state: registers, cycles, instructions and a hash of the RAM
 *   -flat <file>      a 64K image as the whole memory, run from &400 (the 6502 suite on the machine itself)
 *   -test             the debug port at &FCE0 (a byte written there is printed; &FCE1 prints the next frame's hash;
 *                     &FCE2 ends the run with the status written)
 *   -frames <n>       stop after n frames' time (with no window, the default is to run until the test port ends it)
 *   -hold <key>       hold a BBC key (its internal number, in hexadecimal) from the start
 *   -shot <prefix>    write each frame whose hash is printed as <prefix>-<n>.png; and, with no MOS, the ROMs page
 *   -type <text>      type text at the keyboard from 3 seconds in ("\r" or a newline is Return), each key held 60 ms
 *   -screen           at the end, print the text of a mode 7 screen
 *   -script <file>    do what the file says, frame by frame (script.c)
 *   -apart <dir>      keep the changes to discs that cannot be written in dir, not the usual place (disc.c)
 *   -sound, -nosound  the sound to /dev/dsp with no window (paced by it), or not even with one
 *   -wav <file>       the samples made, 16-bit mono at 31250 a second, written raw to the file
 *   -statedir <dir>   keep this instance's state in dir (with no window, which otherwise keeps none)
 *   -flat <file>      a 64K image in place of every ROM (its first half the RAM's contents, the rest slot 15 and the
 *                     MOS), started at &400 with the CRTC as mode 2 has it: a 6502 test suite run on the whole machine
 *   -nowindow         no window even where there is a desktop (so the machine runs unpaced, as in the native tests)
 *   -bench            at the end, print the cycles and instructions run and the time they took
 *   -dump             at the end, print the processor's registers, the cycle count and a hash of the RAM
 *   --cputest <file>, --dormann <file>   the 6502 test suites (cputest.c)
 *   --sha1 <file>     the SHA-1 of a file, as the ROM table uses
 *   -list             say what the ROMs folder holds and what the machine would be fitted with, then end
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#include "beeb.h"
#include "jit.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static machine M;

static int64_t now_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int64_t now_us(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (int64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

/* -bench and -dump: what was run and how long it took; the state it ended in. */
static int bench, dump;
static int64_t bench_from;
static void report(const machine *m) {
  if (bench) {
    double ms = (double)(now_us() - bench_from) / 1000.0;
    jit_report(stdout);
    printf("bench %llu cycles %llu instructions %.1f ms %.2f MHz\n", (unsigned long long)m->now, (unsigned long long)m->cpu.instructions,
           ms, ms > 0 ? (double)m->now / ms / 1000.0 : 0.0);
  }
  if (dump) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < sizeof m->ram; i++) { h ^= m->ram[i]; h *= 0x100000001b3ull; }
    printf("state pc %04x a %02x x %02x y %02x s %02x p %02x cycles %llu instructions %llu ram %016llx\n", m->cpu.pc, m->cpu.a, m->cpu.x,
           m->cpu.y, m->cpu.s, m->cpu.p, (unsigned long long)m->now, (unsigned long long)m->cpu.instructions, (unsigned long long)h);
  }
}

static void usage(void) {
  fprintf(stderr, "usage: beeb [-noboot|-boot] [-roms <dir>] [-wp] [-drive1 <image>] [-state <file>] [-opt <name>=<value>] [image], or beeb -list [-roms <dir>]\n");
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

/* ---- the settings ---- */

/* -opt name=value, for the tests and for a shell: in place of what Configure ▸ BBC Micro set. */
static const char *opts[16];
static int nopts;

const char *option(const char *name) {
  size_t len = strlen(name);
  for (int i = nopts - 1; i >= 0; i--) if (!strncmp(opts[i], name, len) && opts[i][len] == '=') return opts[i] + len + 1;
  char full[128];
  snprintf(full, sizeof full, "personalities.bbc.%s", name);
  return win_option(full);
}

/* The keyboard links (row 0, columns 2 to 9; a link fitted reads as a key held): the mode at the start in the low three
 * bits, as OSBYTE 255 reads them inverted, and bit 3 fitted to make Break boot a disc rather than Shift-Break. */
static uint8_t links_from(const char *mode, const char *boot) {
  int md = *mode >= '0' && *mode <= '7' && !mode[1] ? *mode - '0' : 7;
  return (uint8_t)((~md & 7) | (!strcmp(boot, "break") ? 8 : 0));
}

/* ---- the window's loop ---- */

static int sound;                    /* the sound goes to /dev/dsp, which paces the machine */
static int hushed;                   /* what was buffered has been dropped, and nothing written since */
static int64_t saved_at;             /* when the instance's state was last written */

static void save_instance(machine *m) {
  const char *s = instance_state();
  if (s) { state_save(m, s); saved_at = now_ms(); }
}

static void handle(machine *m, const win_event *e, int nev) {
  for (int i = 0; i < nev; i++) {
    switch (e[i].kind) {
    case WIN_KEY_DOWN:
      if (!strcmp(e[i].code, "ControlLeft") || !strcmp(e[i].code, "ControlRight")) front.ctrl = 1;
      if (!strcmp(e[i].code, "ContextMenu")) { menu_show(m); break; }
      if (keys_break(e[i].code, e[i].key, e[i].mods)) machine_break(m);
      else keys_down(m, e[i].code, e[i].key, e[i].mods, front.keymode);
      break;
    case WIN_KEY_UP:
      if (!strcmp(e[i].code, "ControlLeft") || !strcmp(e[i].code, "ControlRight")) front.ctrl = 0;
      keys_up(m, e[i].code);
      break;
    case WIN_FOCUS_OUT: keys_release_all(m); front.ctrl = 0; save_instance(m); break;
    case WIN_CLOSED: front.quit = 1; break;
    case WIN_CLOSE_REQUEST:
      /* Ctrl-F2 is the desktop's (it closes the window): asked so with Ctrl held, it is the BBC's Ctrl-f2. */
      if (front.ctrl) front_hold(m, 0x72, 3);
      else front.quit = 1;
      break;
    case WIN_QUIT:
      /* The session is ending (a suspend among the reasons): the state kept for the machine to come back with. */
      save_instance(m);
      win_answer_quit(1);
      front.quit = 2;
      break;
    case WIN_MENU_BUTTON: menu_show(m); break;
    case WIN_MENU_CHOICE: menu_chosen(m, e[i].index, e[i].text); break;
    case WIN_DROP: front_drop(m, e[i].text, e[i].shift); break;
    case WIN_CHOSEN: front_chosen(m, e[i].text, e[i].index); break;
    }
  }
}

/* Takes what the window has for the machine, waiting up to timeout_ms for something; 0 once the machine is to end. */
static int pump(machine *m, int timeout_ms) {
  win_event ev[32];
  int n = win_poll(timeout_ms, ev, 32);
  handle(m, ev, n);
  return !front.quit && win_is_open();
}

static void hush(void) { if (sound && !hushed) { audio_hush(); hushed = 1; } }

int main(int argc, char **argv) {
  const char *roms_arg = NULL, *mos = NULL, *shot = NULL, *image = NULL, *type = NULL, *script = NULL, *image1 = NULL;
  const char *wav = NULL, *state = NULL, *statedir = NULL, *flat = NULL;
  int screen = 0, boot = -1, protect = 0, list = 0, want_sound = 0, nosound = 0, nowindow = 0;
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
    else if (!strcmp(a, "-opt") && next) { if (nopts < 16 && strchr(next, '=')) opts[nopts++] = next; i++; }
    else if (!strcmp(a, "-sound")) want_sound = 1;
    else if (!strcmp(a, "-nosound")) nosound = 1;
    else if (!strcmp(a, "-nowindow")) nowindow = 1;
    else if (!strcmp(a, "-flat") && next) { flat = next; i++; }
    else if (!strcmp(a, "-bench")) bench = 1;
    else if (!strcmp(a, "-dump")) dump = 1;
    else if (!strcmp(a, "-wav") && next) { wav = next; i++; }
    else if (!strcmp(a, "-state") && next) { state = next; i++; }
    else if (!strcmp(a, "-statedir") && next) { statedir = next; i++; }
    else if (a[0] == '-') { usage(); return 2; }
    else image = a;
  }

  machine *m = &M;
  machine_init(m);
  m->test_port = test;
  m->shot = shot;

  static rom_set set;
  memset(&set, 0, sizeof set);
  int have_mos;
  static uint8_t all[0x10000];
  if (flat) {
    size_t n;
    have_mos = !load_file(flat, all, sizeof all, &n) && n == sizeof all;
    if (!have_mos) { fprintf(stderr, "beeb: %s: not a 64K image\n", flat); return 2; }
    memcpy(m->roms[15], all + 0x8000, 0x4000); m->rom_kind[15] = ROM_ROM;
    memcpy(m->mos, all + 0xc000, 0x4000);
  } else if (mos) {
    size_t n;
    have_mos = !load_file(mos, m->mos, sizeof m->mos, &n) && n == sizeof m->mos;
    if (!have_mos) { fprintf(stderr, "beeb: %s: not a 16K MOS\n", mos); return 2; }
  } else {
    /* The folder: -roms, else BBC_ROMS, else the one Configure names, else the usual place. */
    const char *env = getenv("BBC_ROMS");
    roms_dfs_wanted = option("dfs");
    roms_scan(&set, roms_dir(roms_arg ? roms_arg : env && *env ? env : option("roms")));
    if (list) { roms_list(&set, stdout); return 0; }
    have_mos = set.mos >= 0 && !roms_load(m, &set);
    front.roms = &set;
  }
  for (int slot = 0; slot < 16; slot++) {
    if (!rom_arg[slot]) continue;
    size_t n;
    if (load_file(rom_arg[slot], m->roms[slot], 0x4000, &n) || (n != 0x2000 && n != 0x4000)) { fprintf(stderr, "beeb: %s: not a ROM\n", rom_arg[slot]); return 2; }
    if (n == 0x2000) memcpy(m->roms[slot] + 0x2000, m->roms[slot], 0x2000);
    m->rom_kind[slot] = ROM_ROM;
  }
  machine_page_roms(m);

  int windowed = !nowindow && win_open(have_mos ? "Model B" : "ROMs needed") == 0;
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
    while (pump(m, 1000)) {}
    return 0;
  }
  if (image && disc_insert(0, image, protect)) image = NULL;
  if (image1) disc_insert(1, image1, protect);
  if ((image || image1) && !mos && set.dfs < 0)
    fprintf(stderr, "beeb: no disc filing system ROM, so the disc cannot be read: add Acorn's DFS (DNFS 1.20 or DFS 0.90) to %s\n", set.dir);
  atexit(discs_flush_all);
  if (boot < 0) boot = image != NULL;
  if (script && script_load(script)) { perror(script); return 2; }
  if (!windowed && frames < 0 && !test && !script && !flat) { fprintf(stderr, "beeb: there is no desktop to show the machine on\n"); return 1; }

  /* The settings (Configure ▸ BBC Micro): the keyboard links, and keys by character or by position. */
  m->links = links_from(option("mode"), option("boot"));
  front.keymode = !strcmp(option("keys"), "position") ? KEYS_POSITIONAL : KEYS_LOGICAL;
  /* The translator (jit.c): on unless the setting or BEEB_TRANSLATE says not. */
  jit_configure(m, strcmp(option("translate"), "off") != 0 && strcmp(option("translate"), "0") != 0);
  machine_power_on(m);
  for (int i = 0; i < nhold; i++) machine_key(m, hold[i], 1);
  if (flat) {
    static const uint8_t mode2[14] = { 127, 80, 98, 0x28, 38, 0, 32, 35, 0x01, 7, 0x67, 8, 0x06, 0x00 };
    memcpy(m->ram, all, sizeof m->ram);
    m->romsel = 15; machine_page_roms(m);
    for (int i = 0; i < 14; i++) { video_crtc_write(&m->vid, 0, (uint8_t)i); video_crtc_write(&m->vid, 1, mode2[i]); }
    video_ula_write(&m->vid, 0, 0xf4);
    m->cpu.reset = 0; m->cpu.pc = 0x400; m->cpu.s = 0xff;
  }
  /* A state to start from: one named, or the one this machine left when its session was suspended. */
  int resumed = 0;
  if (windowed || statedir) {
    if (instance_claim(statedir ? statedir : "/tmp/beeb", argc, argv) && state_load(m, instance_state()) == 0) resumed = 1;
  }
  if (state && !resumed) {
    if (state_load(m, state)) { fprintf(stderr, "beeb: %s: not a state this beeb can load\n", state); return 2; }
    resumed = 1;
  }
  /* Shift-Break: Shift held from the start until the MOS has looked (0.6 seconds), as a person holds it. */
  if (boot && !resumed) front_hold(m, 0x00, 30);
  if ((windowed || want_sound) && !nosound) sound = audio_open() == 0;
  FILE *wavf = wav ? fopen(wav, "wb") : NULL;
  static int16_t samples[PSG_BUF];
  int64_t deadline = now_ms(), shown_at = 0;
  saved_at = now_ms();
  size_t typed = 0;
  int was_stopped = 0;
  front_title();
  if (resumed) front_loaded(NULL);
  bench_from = now_us();
  for (long f = 0; frames < 0 || f < frames; f++) {
    if (windowed) {
      /* Paused, or out of sight (the window iconised, on another workspace, the tab hidden): nothing runs, no sound. */
      if (!pump(m, 0)) break;
      for (;;) {
        int hidden = win_hidden();
        if (hidden && !front.hidden) save_instance(m);
        front.hidden = hidden;
        if (!front.paused && !front.hidden) break;
        hush();
        was_stopped = 1;
        if (!pump(m, 250)) goto end;
      }
      if (was_stopped) { was_stopped = 0; deadline = now_ms(); }
    }
    if (type && f >= 150 && type[typed] && (f - 150) % 6 == 0) {
      char key[2] = { type[typed] == '\n' ? '\r' : type[typed], 0 };
      if (key[0] == '\\' && type[typed + 1] == 'r') { key[0] = '\r'; typed++; }
      keys_type(m, key[0], 1);
      typed++;
    } else if (type && f >= 150 && (f - 150) % 6 == 3) keys_type(m, 0, 0);
    if (script && script_frame(m, f)) break;
    machine_run(m, m->now + CYCLES_PER_FRAME);
    keys_tick(m);
    discs_tick(m->now);
    front.frame = f + 1;
    front_tick(m);
    int ns = psg_take(&m->psg, samples, PSG_BUF);
    if (wavf) fwrite(samples, 2, (size_t)ns, wavf);
    if (m->test_exit >= 0) { report(m); fflush(stdout); if (wavf) fclose(wavf); return m->test_exit; }
    if (windowed && now_ms() - saved_at >= 5000) save_instance(m);
    if (!windowed && !sound) continue;
    if (front.fast) {
      /* As fast as it will go: no sound, the picture at most every 20 ms. */
      hush();
      if (windowed && now_ms() - shown_at >= 20) { win_present(m->fb); shown_at = now_ms(); }
      deadline = now_ms();
      continue;
    }
    if (windowed) win_present(m->fb);
    if (sound) {
      /* Paced by the sound: the write waits while the device holds as much as it is let hold. */
      if (front.muted) memset(samples, 0, sizeof samples[0] * (size_t)ns);
      if (audio_write(samples, ns) == 0) { hushed = 0; continue; }
      sound = 0;                     /* (the device went: the clock paces from here on) */
      deadline = now_ms();
    }
    deadline += 20;
    int64_t t = now_ms();
    if (t - deadline > 200) deadline = t;      /* far behind (the tab slept): start again from now */
    if (!windowed) { int64_t left = deadline - now_ms(); if (left > 0) usleep((useconds_t)left * 1000); continue; }
    do {
      int wait = (int)(deadline - now_ms());
      if (!pump(m, wait > 0 ? wait : 0)) goto end;
    } while (now_ms() < deadline);
  }
end:
  if (front.quit != 2) instance_end();
  if (wavf) fclose(wavf);
  if (screen) print_screen(m);
  report(m);
  fflush(stdout);
  audio_close();
  return 0;
}
