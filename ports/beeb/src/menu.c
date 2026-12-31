/* The BBC Micro's menu: the desktop's own, shown by the Wimp over the window when the menu button is pressed in it (or
 * the keyboard's Menu key), nothing drawn inside the BBC's screen. Break, Shift-Break and Ctrl-Break; Pause; Discs
 * (each drive's disc, Insert from the system's file chooser, Eject, Write-protect; the changes kept apart for discs that cannot be
 * written, each to forget); Speed (real, or as fast as it will go); Keys (by character or by position, and the keys a
 * browser keeps from a page, sent); ROMs (what the folder holds and what each file is used for); State (save and
 * load); Mute; Screenshot; Quit. Also discs dropped on the window: into drive 0, or drive 1 with Shift held.
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#include "beeb.h"
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

front_t front;

/* Where screenshots go: a folder of the user's, as MS-DOS's go in its machine folder's Captures. */
#define SHOTS_DIR "BBC/Screenshots"
/* Where Save state puts the machine (beside the copies of discs kept apart, in the manifest's Choices folder). */
#define STATES_DIR "/home/!Boot/Choices/emulators/BBC/States"

/* ---- keys held for a while (Break's companions, the keys sent) ---- */

static struct { int key; long until; } holds[8];
static int nholds;

void front_hold(machine *m, int key, int frames) {
  if (nholds == 8) return;
  machine_key(m, key, 1);
  holds[nholds].key = key; holds[nholds].until = front.frame + frames;
  nholds++;
}

void front_tick(machine *m) {
  for (int i = 0; i < nholds; i++) {
    if (front.frame < holds[i].until) continue;
    machine_key(m, holds[i].key, 0);
    holds[i--] = holds[--nholds];
  }
  if (front.message[0] && front.frame >= front.message_until) { front.message[0] = 0; front_title(); }
}

void front_title(void) {
  char t[256];
  snprintf(t, sizeof t, "Model B%s%s%s%s", front.paused ? " (paused)" : front.fast ? " (as fast as it will go)" : "",
           front.muted ? " (muted)" : "", front.message[0] ? ": " : "", front.message);
  win_set_title(t);
}

static void note(const char *text) {
  snprintf(front.message, sizeof front.message, "%s", text);
  front.message_until = front.frame + 200;
  front_title();
}

/* ---- the menu as last shown: what each entry does ---- */

enum { A_NONE, A_BREAK, A_BOOT, A_HARD, A_PAUSE, A_INSERT, A_EJECT, A_PROTECT, A_FORGET, A_REAL, A_FAST, A_KEYS, A_SEND,
       A_SAVE_STATE, A_LOAD_STATE, A_MUTE, A_SHOT, A_QUIT };
#define ITEMS 96
static menu_item items[ITEMS];
static struct { int act, arg; } acts[ITEMS];
static char texts[ITEMS][160];
static char kept_paths[16][512];
static int n;

static int add(const char *text, int parent, int act, int arg) {
  if (n == ITEMS) return ITEMS - 1;
  snprintf(texts[n], sizeof texts[0], "%s", text);
  items[n] = (menu_item){ texts[n], parent, 0, 0, 0, NULL, NULL };
  acts[n].act = act; acts[n].arg = arg;
  return n++;
}

/* The keys a browser keeps from a page outside full screen (Chromium: Ctrl-N, Ctrl-T, Ctrl-W), which BBC programs
 * use (page mode on, VDU 20, VDU 23): sent as pressed. */
static const struct { const char *name; uint8_t key; } SENT[] = { { "Ctrl-N", 0x55 }, { "Ctrl-T", 0x23 }, { "Ctrl-W", 0x21 } };

static const char *leaf(const char *path) { const char *s = strrchr(path, '/'); return s ? s + 1 : path; }

/* A state loaded: `said`, or the disc it names that is not there for this machine. */
void front_loaded(const char *said) {
  char msg[160];
  if (state_missing[0]) { snprintf(msg, sizeof msg, "put %.80s in again: it could not be read", leaf(state_missing)); note(msg); }
  else if (said) note(said);
}

static void state_path(char *out, size_t size) {
  /* One state for each disc in drive 0 (by its name), or for the machine with none. */
  char name[128];
  snprintf(name, sizeof name, "%s", drives[0].loaded ? leaf(drives[0].path) : "BBC Micro");
  for (char *s = name; *s; s++) if (*s == '/') *s = '_';
  snprintf(out, size, "%s/%s.state", STATES_DIR, name);
}

void menu_show(machine *m) {
  (void)m;
  n = 0;
  add("Break", -1, A_BREAK, 0); items[0].keys = "Pause";
  add("Shift-Break (boot)", -1, A_BOOT, 0);
  add("Ctrl-Break (hard reset)", -1, A_HARD, 0);
  int p = add("Pause", -1, A_PAUSE, 0); items[p].ticked = front.paused; items[p].separator = 1;
  int discs = add("Discs", -1, A_NONE, 0);
  for (int u = 0; u < 2; u++) {
    char t[64];
    snprintf(t, sizeof t, "Drive %d", u);
    int d = add(t, discs, A_NONE, 0);
    int what = add(drives[u].loaded ? leaf(drives[u].path) : "No disc", d, A_NONE, 0);
    items[what].disabled = 1; items[what].separator = 1;
    /* (Insert... opens the system's file chooser for a disc image (ADR 0139), which lends what the user picks to a
       confined machine; where there is none, a path is typed instead: insert_typed.) */
    add("Insert...", d, A_INSERT, u);
    int ej = add("Eject", d, A_EJECT, u); items[ej].disabled = !drives[u].loaded;
    int wp = add("Write-protect", d, A_PROTECT, u); items[wp].ticked = drives[u].protect;
  }
  /* The changes to discs that could not be written, kept apart: each named by its original, chosen to forget it. */
  int apart = add("Changes kept apart", discs, A_NONE, 0);
  int kept = 0;
  DIR *dir = opendir(discs_apart_dir);
  if (dir) {
    struct dirent *e;
    while ((e = readdir(dir)) && kept < 16) {
      size_t len = strlen(e->d_name);
      if (len < 5 || (strcmp(e->d_name + len - 4, ".ssd") && strcmp(e->d_name + len - 4, ".dsd"))) continue;
      snprintf(kept_paths[kept], sizeof kept_paths[0], "%s/%s", discs_apart_dir, e->d_name);
      char name[600], orig[512] = "";
      snprintf(name, sizeof name, "%s.name", kept_paths[kept]);
      size_t got = 0;
      if (!load_file(name, (uint8_t *)orig, sizeof orig - 1, &got)) orig[got] = 0;
      char t[160];
      snprintf(t, sizeof t, "Forget the changes to %s", orig[0] ? leaf(orig) : e->d_name);
      add(t, apart, A_FORGET, kept);
      kept++;
    }
    closedir(dir);
  }
  if (!kept) { int none = add("None", apart, A_NONE, 0); items[none].disabled = 1; }
  int speed = add("Speed", -1, A_NONE, 0);
  int r = add("Real", speed, A_REAL, 0); items[r].ticked = !front.fast;
  int f = add("As fast as it will go", speed, A_FAST, 0); items[f].ticked = front.fast;
  int keys = add("Keys", -1, A_NONE, 0);
  int c = add("By character", keys, A_KEYS, KEYS_LOGICAL); items[c].ticked = front.keymode == KEYS_LOGICAL;
  int ps = add("By position", keys, A_KEYS, KEYS_POSITIONAL); items[ps].ticked = front.keymode == KEYS_POSITIONAL; items[ps].separator = 1;
  for (int i = 0; i < 3; i++) { char t[32]; snprintf(t, sizeof t, "Send %s", SENT[i].name); add(t, keys, A_SEND, i); }
  /* What the ROMs folder holds and what each file is used for (beeb -list's lines). */
  int roms = add("ROMs", -1, A_NONE, 0);
  if (front.roms) {
    char *buf = NULL; size_t size = 0;
    FILE *mem = open_memstream(&buf, &size);
    if (mem) {
      roms_list(front.roms, mem);
      fclose(mem);
      for (char *line = strtok(buf, "\n"); line; line = strtok(NULL, "\n")) {
        while (*line == ' ') line++;
        int e = add(line, roms, A_NONE, 0);
        items[e].disabled = 1;
      }
      free(buf);
    }
  } else { int e = add("The machine's own, given by the test", roms, A_NONE, 0); items[e].disabled = 1; }
  int st = add("State", -1, A_NONE, 0);
  add("Save state", st, A_SAVE_STATE, 0);
  char path[600];
  struct stat sb;
  state_path(path, sizeof path);
  int ld = add("Load state", st, A_LOAD_STATE, 0); items[ld].disabled = stat(path, &sb) != 0;
  int mu = add("Mute", -1, A_MUTE, 0); items[mu].ticked = front.muted;
  add("Screenshot", -1, A_SHOT, 0);
  add("Quit", -1, A_QUIT, 0);
  win_menu("BBC Micro", items, n);
}

static void screenshot(machine *m) {
  const char *home = getenv("HOME");
  char dir[512], path[600];
  snprintf(dir, sizeof dir, "%s/%s", home && *home ? home : "/home", SHOTS_DIR);
  char p[512];
  snprintf(p, sizeof p, "%s", dir);
  for (char *s = p + 1; *s; s++) if (*s == '/') { *s = 0; mkdir(p, 0777); *s = '/'; }
  mkdir(p, 0777);
  time_t t = time(NULL);
  struct tm tm;
  localtime_r(&t, &tm);
  snprintf(path, sizeof path, "%s/beeb-%04d%02d%02d-%02d%02d%02d.png", dir, tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
  char msg[160];
  if (png_write(path, m->fb, BEEB_W, BEEB_H) == 0) snprintf(msg, sizeof msg, "saved %s", leaf(path));
  else snprintf(msg, sizeof msg, "the screenshot could not be saved (%s)", strerror(errno));
  note(msg);
}

static int image_path(const char *path) {
  size_t len = strlen(path);
  if (len < 5) return 0;
  const char *e = path + len - 4;
  return e[0] == '.' && ((e[1] | 0x20) == 's' || (e[1] | 0x20) == 'd') && (e[2] | 0x20) == 's' && (e[3] | 0x20) == 'd';
}

static void insert(int unit, const char *path) {
  if (!*path) return;
  if (!image_path(path)) { note("only .ssd and .dsd disc images go in a drive"); return; }
  int protect = drives[unit].loaded ? drives[unit].protect : 0;
  char msg[160];
  if (disc_insert(unit, path, protect) == 0) snprintf(msg, sizeof msg, "%s in drive %d", leaf(path), unit);
  else snprintf(msg, sizeof msg, "%s could not be read", leaf(path));
  note(msg);
}

/* The folder of the disc in a drive now ("" if none: the chooser then opens at home, the field at /home/). */
static void disc_folder(int unit, char *out, size_t size) {
  out[0] = 0;
  if (!drives[unit].loaded) return;
  snprintf(out, size, "%s", drives[unit].path);
  char *s = strrchr(out, '/');
  if (s) s[1] = 0;
}

/* The drive the chooser was opened for. */
static int choosing;

/* Without the chooser (an older desktop, or none running): a menu of one field to type the disc's path in, as Insert
 * was before, which holds the folder of the disc there now, else the home folder. */
static void insert_typed(int unit) {
  static char field[512];
  char t[64];
  disc_folder(unit, field, sizeof field);
  if (!field[0]) snprintf(field, sizeof field, "/home/");
  n = 0;
  snprintf(t, sizeof t, "Insert in drive %d", unit);
  int i = add(t, -1, A_INSERT, unit);
  items[i].field = field;
  win_menu("Disc's path", items, n);
}

static void insert_chosen(int unit) {
  char title[64], start[512];
  snprintf(title, sizeof title, "Insert a disc in drive %d", unit);
  disc_folder(unit, start, sizeof start);
  if (win_choose(title, start, "ssd,dsd") != 0) { insert_typed(unit); return; }
  choosing = unit;
}

void front_chosen(machine *m, const char *paths, int count) {
  (void)m;
  char path[600];
  if (count < 1) return;
  snprintf(path, sizeof path, "%.*s", (int)strcspn(paths, "\n"), paths);
  insert(choosing, path);
}

void front_drop(machine *m, const char *paths, int shift) {
  (void)m;
  /* The first disc image dropped goes in drive 0 (drive 1 with Shift held), a second in the other. */
  int unit = shift ? 1 : 0, done = 0;
  char buf[1024];
  snprintf(buf, sizeof buf, "%s", paths);
  for (char *line = strtok(buf, "\n"); line && done < 2; line = strtok(NULL, "\n")) {
    if (line[0] != '/' || !image_path(line)) continue;
    insert(unit, line);
    unit ^= 1; done++;
  }
  if (!done) note("only .ssd and .dsd disc images go in a drive");
}

void menu_chosen(machine *m, int index, const char *text) {
  if (index < 0 || index >= n) return;
  int arg = acts[index].arg;
  char path[600];
  switch (acts[index].act) {
  case A_BREAK: machine_break(m); break;
  case A_BOOT: front_hold(m, 0x00, 30); machine_break(m); break;     /* Shift held 0.6 s, as a person holds it */
  case A_HARD: front_hold(m, 0x01, 5); machine_break(m); break;
  case A_PAUSE: front.paused = !front.paused; front_title(); break;
  case A_INSERT: if (text && *text) insert(arg, text); else insert_chosen(arg); break;
  case A_EJECT: disc_eject(arg); break;
  case A_PROTECT: drives[arg].protect = !drives[arg].protect; break;
  case A_FORGET: disc_forget(kept_paths[arg]); break;
  case A_REAL: front.fast = 0; front_title(); break;
  case A_FAST: front.fast = 1; front_title(); break;
  case A_KEYS: front.keymode = arg; keys_release_all(m); break;
  case A_SEND: front_hold(m, 0x01, 4); front_hold(m, SENT[arg].key, 4); break;
  case A_SAVE_STATE:
    state_path(path, sizeof path);
    { char d[600]; snprintf(d, sizeof d, "%s", STATES_DIR); mkdir(d, 0777); }
    note(state_save(m, path) == 0 ? "state saved" : "the state could not be saved");
    break;
  case A_LOAD_STATE:
    state_path(path, sizeof path);
    keys_release_all(m);
    if (state_load(m, path) == 0) front_loaded("state loaded"); else note("the state could not be loaded");
    break;
  case A_MUTE: front.muted = !front.muted; front_title(); break;
  case A_SHOT: screenshot(m); break;
  case A_QUIT: front.quit = 1; break;
  }
}
