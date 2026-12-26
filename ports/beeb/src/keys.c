/* The computer's keyboard as the BBC's. Keys are pressed in the BBC's matrix (machine_key), by their internal key
 * numbers (row x 16 + column, as the Advanced User Guide lists them).
 *
 * Letters, digits, Space, Return, Shift, Ctrl, Caps Lock, Tab, Escape, the arrows, Delete (Backspace) and the function
 * keys go by place (the DOM's code). Punctuation, in the logical mode (the default), goes by the character the key
 * types (the DOM's key): the BBC key that types that character is pressed, with the BBC's Shift held or let go for that
 * keystroke whatever the computer's Shift is doing, and held for at least two keyboard scans. In the positional mode
 * punctuation goes by place too. f0 is F10, F1 to F9 are f1 to f9, Copy is End, Shift Lock is Alt-Caps Lock; Break is
 * Pause or Alt-B (keys_break), which the front end handles. Every Alt combination is otherwise the front end's.
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#include "beeb.h"
#include <stdio.h>
#include <string.h>

enum { K_SHIFT = 0x00, K_CTRL = 0x01 };

/* By place: the DOM's code to the BBC's key number. */
static const struct { const char *code; uint8_t k; } PLACE[] = {
  { "ShiftLeft", 0x00 }, { "ShiftRight", 0x00 }, { "ControlLeft", 0x01 }, { "ControlRight", 0x01 },
  { "KeyQ", 0x10 }, { "Digit3", 0x11 }, { "Digit4", 0x12 }, { "Digit5", 0x13 }, { "F4", 0x14 }, { "Digit8", 0x15 },
  { "F7", 0x16 }, { "Minus", 0x17 }, { "Equal", 0x18 }, { "ArrowLeft", 0x19 },
  { "F10", 0x20 }, { "KeyW", 0x21 }, { "KeyE", 0x22 }, { "KeyT", 0x23 }, { "Digit7", 0x24 }, { "KeyI", 0x25 },
  { "Digit9", 0x26 }, { "Digit0", 0x27 }, { "Backquote", 0x28 }, { "ArrowDown", 0x29 },
  { "Digit1", 0x30 }, { "Digit2", 0x31 }, { "KeyD", 0x32 }, { "KeyR", 0x33 }, { "Digit6", 0x34 }, { "KeyU", 0x35 },
  { "KeyO", 0x36 }, { "KeyP", 0x37 }, { "BracketRight", 0x38 }, { "ArrowUp", 0x39 },
  { "CapsLock", 0x40 }, { "KeyA", 0x41 }, { "KeyX", 0x42 }, { "KeyF", 0x43 }, { "KeyY", 0x44 }, { "KeyJ", 0x45 },
  { "KeyK", 0x46 }, { "BracketLeft", 0x47 }, { "Quote", 0x48 }, { "Enter", 0x49 }, { "NumpadEnter", 0x49 },
  { "KeyS", 0x51 }, { "KeyC", 0x52 }, { "KeyG", 0x53 }, { "KeyH", 0x54 }, { "KeyN", 0x55 }, { "KeyL", 0x56 },
  { "Semicolon", 0x57 }, { "Backslash", 0x58 }, { "Backspace", 0x59 }, { "Delete", 0x59 },
  { "Tab", 0x60 }, { "KeyZ", 0x61 }, { "Space", 0x62 }, { "KeyV", 0x63 }, { "KeyB", 0x64 }, { "KeyM", 0x65 },
  { "Comma", 0x66 }, { "Period", 0x67 }, { "Slash", 0x68 }, { "End", 0x69 },
  { "Escape", 0x70 }, { "F1", 0x71 }, { "F2", 0x72 }, { "F3", 0x73 }, { "F5", 0x74 }, { "F6", 0x75 }, { "F8", 0x76 },
  { "F9", 0x77 }, { "IntlBackslash", 0x78 }, { "ArrowRight", 0x79 },
  { 0, 0 } };

/* By character: the BBC key that types it, and whether with Shift. */
static const struct { const char *ch; uint8_t k, shift; } CHAR[] = {
  { "!", 0x30, 1 }, { "\"", 0x31, 1 }, { "#", 0x11, 1 }, { "$", 0x12, 1 }, { "%", 0x13, 1 }, { "&", 0x34, 1 },
  { "'", 0x24, 1 }, { "(", 0x15, 1 }, { ")", 0x26, 1 }, { "-", 0x17, 0 }, { "=", 0x17, 1 }, { "^", 0x18, 0 },
  { "~", 0x18, 1 }, { "\\", 0x78, 0 }, { "|", 0x78, 1 }, { "@", 0x47, 0 }, { "[", 0x38, 0 }, { "{", 0x38, 1 },
  { "_", 0x28, 0 }, { "\xc2\xa3", 0x28, 1 }, { "`", 0x28, 1 }, { ";", 0x57, 0 }, { "+", 0x57, 1 }, { ":", 0x48, 0 },
  { "*", 0x48, 1 }, { "]", 0x58, 0 }, { "}", 0x58, 1 }, { ",", 0x66, 0 }, { "<", 0x66, 1 }, { ".", 0x67, 0 },
  { ">", 0x67, 1 }, { "/", 0x68, 0 }, { "?", 0x68, 1 },
  { 0, 0, 0 } };

/* The keys held, by the computer's code, and what each pressed. */
#define HELD_MAX 16
static struct { char code[24]; int k; int forced; int shift; uint64_t at; int releasing; } held[HELD_MAX];
static int nheld, phys_shift;
static uint64_t now_of(machine *m) { return m->now; }

static int place(const char *code) {
  for (int i = 0; PLACE[i].code; i++) if (!strcmp(PLACE[i].code, code)) return PLACE[i].k;
  return -1;
}

/* The BBC's Shift: forced by the newest logical keystroke held, else the computer's. */
static int shift_wanted(void) {
  for (int i = nheld - 1; i >= 0; i--) if (held[i].forced) return held[i].shift;
  return phys_shift;
}
static int shift_down;
static void shift_update(machine *m) {
  int want = shift_wanted();
  if (want != shift_down) { machine_key(m, K_SHIFT, want); shift_down = want; }
}

int keys_break(const char *code, const char *key, uint32_t mods) {
  (void)key;
  return !strcmp(code, "Pause") || ((mods & 4) && !strcmp(code, "KeyB"));
}

/* (A keystroke is held for at least 40 ms of the machine's time, two scans of the MOS's keyboard routine.) */
#define HOLD_CYCLES 80000

/* Typing faster than the machine can take it (a burst of events in one slice, as a busy computer or a paste gives):
 * while a keystroke already let go is still being held out, later presses and releases wait in order, so that the
 * MOS sees one keystroke after another rather than several keys down at once, which its two-key rollover ignores. Keys
 * held down together on purpose (none of them let go) are not delayed. */
#define WAIT_MAX 512
static struct { char code[24]; char key[8]; uint32_t mods; int mode; int down; } waiting[WAIT_MAX];
static int nwaiting;
static uint64_t let_go_at;                  /* when a waiting keystroke last let a key go: the MOS must see it up */
static int holding_out(machine *m) {
  for (int i = 0; i < nheld; i++) if (held[i].releasing) return 1;
  return nwaiting && now_of(m) - let_go_at < HOLD_CYCLES / 2;
}
static int wait_turn(machine *m, const char *code, const char *key, uint32_t mods, int mode, int down) {
  if (!nwaiting && !holding_out(m)) return 0;
  if (nwaiting == WAIT_MAX) return 1;                                   /* (dropped: far ahead of the machine) */
  snprintf(waiting[nwaiting].code, sizeof waiting[0].code, "%s", code);
  snprintf(waiting[nwaiting].key, sizeof waiting[0].key, "%s", key ? key : "");
  waiting[nwaiting].mods = mods; waiting[nwaiting].mode = mode; waiting[nwaiting].down = down;
  nwaiting++;
  return 1;
}

static void key_down(machine *m, const char *code, const char *key, uint32_t mods, int mode);
static void key_up(machine *m, const char *code);

void keys_down(machine *m, const char *code, const char *key, uint32_t mods, int mode) {
  if (!wait_turn(m, code, key, mods, mode, 1)) key_down(m, code, key, mods, mode);
}

void keys_up(machine *m, const char *code) {
  if (!wait_turn(m, code, 0, 0, 0, 0)) key_up(m, code);
}

static void key_down(machine *m, const char *code, const char *key, uint32_t mods, int mode) {
  for (int i = 0; i < nheld; i++) if (!strcmp(held[i].code, code) && !held[i].releasing) return;   /* (repeats) */
  if (!strcmp(code, "ShiftLeft") || !strcmp(code, "ShiftRight")) { phys_shift = 1; shift_update(m); return; }
  if ((mods & 4) && strcmp(code, "CapsLock")) return;        /* Alt combinations are the front end's */
  int k = -1, forced = 0, shift = 0;
  if ((mods & 4) && !strcmp(code, "CapsLock")) k = 0x50;     /* Shift Lock */
  else if (mode == KEYS_LOGICAL && key[0] && (unsigned char)key[0] >= 0x20 && strcmp(key, " ")
           && !((key[0] >= 'a' && key[0] <= 'z') || (key[0] >= 'A' && key[0] <= 'Z') || (key[0] >= '0' && key[0] <= '9'))) {
    for (int i = 0; CHAR[i].ch; i++) if (!strcmp(CHAR[i].ch, key)) { k = CHAR[i].k; forced = 1; shift = CHAR[i].shift; break; }
    if (k < 0) k = place(code);
  } else k = place(code);
  if (k < 0 || nheld == HELD_MAX) return;
  snprintf(held[nheld].code, sizeof held[nheld].code, "%s", code);
  held[nheld].k = k; held[nheld].forced = forced; held[nheld].shift = shift; held[nheld].at = now_of(m); held[nheld].releasing = 0;
  nheld++;
  shift_update(m);
  if (k != K_SHIFT) machine_key(m, k, 1);
}

static void drop(machine *m, int i) {
  if (held[i].k != K_SHIFT) machine_key(m, held[i].k, 0);
  memmove(held + i, held + i + 1, sizeof held[0] * (size_t)(nheld - i - 1));
  nheld--;
  shift_update(m);
}


static void key_up(machine *m, const char *code) {
  if (!strcmp(code, "ShiftLeft") || !strcmp(code, "ShiftRight")) { phys_shift = 0; shift_update(m); return; }
  for (int i = 0; i < nheld; i++) {
    if (strcmp(held[i].code, code) || held[i].releasing) continue;
    if (now_of(m) - held[i].at < HOLD_CYCLES) held[i].releasing = 1;
    else drop(m, i);
    return;
  }
}

void keys_tick(machine *m) {
  for (int i = 0; i < nheld; i++)
    if (held[i].releasing && now_of(m) - held[i].at >= HOLD_CYCLES) { drop(m, i); i--; let_go_at = now_of(m); }
  int n = 0;
  while (n < nwaiting && !holding_out(m)) {
    if (waiting[n].down) key_down(m, waiting[n].code, waiting[n].key, waiting[n].mods, waiting[n].mode);
    else key_up(m, waiting[n].code);
    n++;
  }
  memmove(waiting, waiting + n, sizeof waiting[0] * (size_t)(nwaiting - n));
  nwaiting -= n;
}

void keys_release_all(machine *m) {
  nwaiting = 0;
  while (nheld) drop(m, nheld - 1);
  phys_shift = 0; shift_update(m);
}

/* Typing for the tests (-type): the key that types c pressed (with Shift as it needs), or, with c 0, let go. */
void keys_type(machine *m, char c, int down) {
  static int k = -1, shifted;
  if (!down) {
    if (k >= 0) machine_key(m, k, 0);
    if (shifted) machine_key(m, K_SHIFT, 0);
    k = -1; shifted = 0;
    return;
  }
  char s[2] = { c, 0 };
  int shift = 0;
  k = -1;
  if (c == '\r') k = 0x49;
  else if (c == ' ') k = 0x62;
  else if (c >= 'A' && c <= 'Z') { char code[8] = "KeyA"; code[3] = c; k = place(code); }
  else if (c >= 'a' && c <= 'z') { char code[8] = "KeyA"; code[3] = (char)(c - 32); k = place(code); shift = 1; }
  else if (c >= '0' && c <= '9') { char code[8] = "Digit0"; code[5] = c; k = place(code); }
  else for (int i = 0; CHAR[i].ch; i++) if (!strcmp(CHAR[i].ch, s)) { k = CHAR[i].k; shift = CHAR[i].shift; break; }
  if (k < 0) return;
  if (shift) machine_key(m, K_SHIFT, 1);
  shifted = shift;
  machine_key(m, k, 1);
}
