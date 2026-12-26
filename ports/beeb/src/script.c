/* Scripts for the tests (beeb -script <file>): what a person would do at the machine, frame by frame, and what the test
 * reads back. One command a line:
 *   wait <n>            let n frames (20 ms each) pass
 *   type <text>         type the text, a key every 6 frames, each held for 3 (\r is Return, \e Escape, \\ a \)
 *   hold <key>          press a BBC key by its internal number in hexadecimal (00 Shift, 01 Ctrl, 69 Copy, ...)
 *   release <key>       let it go
 *   press <key> [n]     press it and let it go, n times (each held 3 frames, 3 between)
 *   break               the Break key (the processor reset): with Shift held a disc boots, with Ctrl a hard reset
 *   screen              print the text of a mode 7 screen
 *   hash [file]         print the hash of the next frame completed (and write it to file as a PNG)
 *   peek <addr> <n>     print n bytes of memory from addr (hexadecimal)
 *   clock               print the emulated time in centiseconds and the frames begun
 *   video               print the addressable latch, the ULA's control register and the CRTC's registers
 *   savestate <file>    save the machine's state; loadstate <file> load one
 *   die                 write this instance's state (-statedir) and end at once, as a suspended session leaves it
 *   quit                end the run
 * Blank lines and lines starting with # are skipped.
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#include "beeb.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void print_screen(machine *m);

static char *lines[1024];
static int nlines, at;
static long busy_until;
static char typing[512];
static size_t typed, typelen;
static long type_next;
static int press_key, press_left;
static long press_next;

int script_load(const char *path) {
  static char buf[1 << 16];
  size_t n;
  if (load_file(path, (uint8_t *)buf, sizeof buf - 1, &n)) return -1;
  buf[n] = 0;
  for (char *s = strtok(buf, "\n"); s && nlines < 1024; s = strtok(NULL, "\n")) {
    while (*s == ' ' || *s == '\t') s++;
    if (*s && *s != '#') lines[nlines++] = s;
  }
  return 0;
}

static void unescape(const char *s) {
  typelen = typed = 0;
  for (; *s && typelen < sizeof typing - 1; s++) {
    char c = *s;
    if (c == '\\' && s[1]) { s++; c = *s == 'r' ? '\r' : *s == 'e' ? 27 : *s; }
    typing[typelen++] = c;
  }
}

/* Called before each frame is run; returns 1 when the script asks the run to end. */
int script_frame(machine *m, long frame) {
  if (typed < typelen) {
    if (frame == type_next) keys_type(m, typing[typed], 1);
    else if (frame == type_next + 3) { keys_type(m, 0, 0); typed++; type_next += 6; }
    return 0;
  }
  if (press_left) {
    if (frame == press_next) machine_key(m, press_key, 1);
    else if (frame == press_next + 3) { machine_key(m, press_key, 0); press_left--; press_next += 6; }
    return 0;
  }
  if (frame < busy_until) return 0;
  while (at < nlines) {
    char *l = lines[at++];
    char *arg = strchr(l, ' ');
    size_t cmdlen = arg ? (size_t)(arg - l) : strlen(l);
    if (arg) arg++;
#define IS(s) (cmdlen == sizeof s - 1 && !strncmp(l, s, cmdlen))
    if (IS("wait")) { busy_until = frame + (arg ? atol(arg) : 1); return 0; }
    if (IS("type")) { unescape(arg ? arg : ""); type_next = frame; return script_frame(m, frame); }
    if (IS("press")) {
      char *end;
      press_key = (int)strtol(arg ? arg : "", &end, 16);
      press_left = (int)strtol(end, NULL, 10);
      if (press_left < 1) press_left = 1;
      press_next = frame;
      return script_frame(m, frame);
    }
    if (IS("hold")) machine_key(m, (int)strtol(arg ? arg : "", NULL, 16), 1);
    else if (IS("release")) machine_key(m, (int)strtol(arg ? arg : "", NULL, 16), 0);
    else if (IS("break")) machine_break(m);
    else if (IS("screen")) print_screen(m);
    else if (IS("hash")) {
      m->want_hash = 1;
      m->shot_once[0] = 0;
      if (arg) snprintf(m->shot_once, sizeof m->shot_once, "%s", arg);
    } else if (IS("peek")) {
      char *end;
      unsigned long a = strtoul(arg ? arg : "", &end, 16);
      long n = strtol(end, NULL, 16);
      printf("%04lx:", a);
      for (long i = 0; i < n; i++) printf(" %02x", m->rd_page[((a + (unsigned long)i) >> 8) & 0xff][(a + (unsigned long)i) & 0xff]);
      printf("\n");
    } else if (IS("clock")) printf("clock %llu cs, %u frames\n", (unsigned long long)(m->now / 20000), m->vid.frames);
    else if (IS("video")) {
      printf("latch %02x ula %02x crtc", m->latch, m->vid.ula_ctrl);
      for (int i = 0; i < 16; i++) printf(" %02x", m->vid.reg[i]);
      printf("\n");
    }
    else if (IS("savestate")) printf("savestate %d\n", state_save(m, arg ? arg : ""));
    else if (IS("loadstate")) { keys_release_all(m); printf("loadstate %d\n", state_load(m, arg ? arg : "")); }
    else if (IS("die")) { if (instance_state()) state_save(m, instance_state()); fflush(stdout); _exit(0); }
    else if (IS("quit")) return 1;
    else { fprintf(stderr, "beeb: script: %s?\n", l); return 1; }
#undef IS
  }
  return 0;
}

