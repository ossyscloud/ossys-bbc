/* The machine's screen as one OSSys window: a canvas with a pixel surface of 640 x 512 that scales to the window (the
 * Wimp's set-fit: the shape kept, black bars, pixels crisp), raw input for the keys (key-down and key-up with the DOM's
 * code and key), the desktop's own menu (show-menu: nothing is drawn inside the BBC's screen), files dropped on it,
 * the system's file chooser for a disc (choose-file, ADR 0139),
 * whether it can be seen (the surface's state), and the personality's settings (get-option, which a program the user has
 * confined may ask only for its own, personalities.bbc.*). Built natively, for the tests, there is no window.
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#include "beeb.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Whether the window takes the desktop's keys while it has the keyboard (window.set-capture-keys, ADR 0125). The BBC
 * needs none of them: f0 is F10, Break is Pause or Alt-B, Copy is End, Escape and the Ctrl and Shift combinations are
 * the page's to give already. So F12, Ctrl-Alt-Left and -Right and Ctrl-PageUp and -PageDown stay the desktop's. The
 * one the BBC can use, Ctrl-f2 (Ctrl-F2, which closes a window), is had another way: the window asks before it is
 * closed, and a close asked for while Ctrl is held is Ctrl-f2 (main.c). Turning this round is this one line. */
#define TAKE_DESKTOP_KEYS 0

#ifdef __wasm__
#include <ossys/surface.h>
#include <ossys/wimp.h>

static ossys_handle win, wimp;
static int32_t surface;
static uint32_t win_id;
/* The request to the system's file chooser while it is open (ADR 0139), and its id. */
static ossys_handle choice;
static uint32_t choice_id;

int win_open(const char *title) {
  if (!wimp && ossys_lookup(OSSYS_DESKTOP_WIMP, &wimp) != 0) { wimp = 0; return -1; }
  ossys_desktop_error_t error;
  if (ossys_desktop_wimp_create_canvas(wimp, title, BEEB_W, BEEB_H, &win, &error) != 0) { win = 0; return -1; }
  ossys_desktop_window_id(win, &win_id);
  ossys_desktop_window_set_input(win, true, false);
  { bool fitted; ossys_desktop_window_set_fit(win, true, &fitted); }
  if (TAKE_DESKTOP_KEYS) { bool taken; ossys_desktop_window_set_capture_keys(win, true, &taken); }
  ossys_desktop_window_set_ask_close(win, true);
  surface = ossys_surface_create(BEEB_W, BEEB_H, OSSYS_SURFACE_RGBX);
  if (surface <= 0 || ossys_surface_attach(win, surface) != 0) { ossys_desktop_window_close(win); win = 0; return -1; }
  ossys_desktop_window_focus(win);
  return 0;
}

int win_is_open(void) { return win != 0; }

int win_hidden(void) {
  if (!win || surface <= 0) return 0;
  int32_t state = ossys_surface_state(surface);
  return state > 0 && (state & OSSYS_SURFACE_ATTACHED) && !(state & OSSYS_SURFACE_SHOWN);
}

void win_present(const uint32_t *fb) {
  if (!win || surface <= 0) return;
  ossys_rect_t r = { 0, 0, BEEB_W, BEEB_H };
  ossys_surface_present(surface, fb, BEEB_W * 4, &r, 1);
}

void win_set_title(const char *title) { if (win) ossys_desktop_window_set_title(win, title); }

void win_close(void) { if (win) { ossys_desktop_window_close(win); win = 0; } }

void win_answer_quit(int agree) { if (wimp) ossys_desktop_wimp_answer_quit(wimp, agree != 0); }

const char *win_option(const char *name) {
  static char kept[8][512];
  static int next;
  if (!wimp && ossys_lookup(OSSYS_DESKTOP_WIMP, &wimp) != 0) { wimp = 0; return ""; }
  const char *v = NULL;
  if (ossys_desktop_wimp_get_option(wimp, name, &v) != 0 || !v) return "";
  char *k = kept[next++ & 7];
  snprintf(k, sizeof kept[0], "%s", v);
  return k;
}

int win_menu(const char *title, const menu_item *items, int n) {
  if (!win || n <= 0) return -1;
  ossys_desktop_menu_entry_t *list = calloc((size_t)n, sizeof *list);
  if (!list) return -1;
  for (int i = 0; i < n; i++) {
    list[i] = ossys_menu_entry(items[i].text);
    list[i].parent = items[i].parent;
    list[i].disabled = items[i].disabled != 0;
    list[i].ticked = items[i].ticked != 0;
    list[i].separator = items[i].separator != 0;
    list[i].keys = items[i].keys ? items[i].keys : "";
    list[i].field.some = items[i].field != NULL;
    list[i].field.value = items[i].field;
  }
  ossys_desktop_menu_entry_list_t all = { list, (uint32_t)n };
  int r = ossys_desktop_wimp_show_menu(wimp, title, all, NULL);
  free(list);
  return r;
}

int win_choose(const char *title, const char *start, const char *types) {
  if (!wimp || !win) return -1;
  const char *each[4];
  char kept[64];
  uint32_t n = 0;
  snprintf(kept, sizeof kept, "%s", types);
  for (char *at = strtok(kept, ","); at && n < 4; at = strtok(NULL, ",")) each[n++] = at;
  /* (Asked again for the other drive while it is open: the first is withdrawn, its window closed.) */
  if (choice) { ossys_drop(choice); choice = 0; }
  ossys_desktop_file_choice_options_t options = { title, start, { each, n }, false, false };
  if (ossys_desktop_wimp_choose_file(wimp, options, &choice, NULL) != 0) { choice = 0; return -1; }
  if (ossys_desktop_file_choice_id(choice, &choice_id) != 0) choice_id = 0;
  return 0;
}

int win_poll(int timeout_ms, win_event *out, int max) {
  if (!win) return 0;
  ossys_desktop_input_event_list_t list;
  ossys_desktop_error_t error;
  ossys_release();
  if (ossys_desktop_wimp_poll_input(wimp, timeout_ms, 64, &list, &error) != 0) return 0;
  int n = 0, answered = 0;
  for (uint32_t i = 0; i < list.len && n < max; i++) {
    const ossys_desktop_input_event_t *e = &list.items[i];
    const ossys_desktop_event_t *ev = &e->event;
    win_event *o = &out[n];
    memset(o, 0, sizeof *o);
    /* (The chooser's answer: the request is let go once the events have been read.) */
    if (ev->kind == OSSYS_DESKTOP_EVENT_KIND_FILE_CHOSEN) {
      if (!choice || ev->target != choice_id) continue;
      answered = 1;
      o->kind = WIN_CHOSEN; o->index = ev->index;
      snprintf(o->text, sizeof o->text, "%s", ev->text ? ev->text : "");
      n++;
      continue;
    }
    /* (A menu's choice and the session's end are the program's, whatever window they name.) */
    if (ev->kind == OSSYS_DESKTOP_EVENT_KIND_MENU_CHOICE) {
      o->kind = WIN_MENU_CHOICE; o->index = ev->index;
      snprintf(o->text, sizeof o->text, "%s", ev->text ? ev->text : "");
      n++;
      continue;
    }
    if (ev->kind == OSSYS_DESKTOP_EVENT_KIND_QUIT_REQUEST) { o->kind = WIN_QUIT; n++; continue; }
    if (ev->target != win_id) continue;
    switch (ev->kind) {
    case OSSYS_DESKTOP_EVENT_KIND_KEY_DOWN: o->kind = WIN_KEY_DOWN; break;
    case OSSYS_DESKTOP_EVENT_KIND_KEY_UP: o->kind = WIN_KEY_UP; break;
    case OSSYS_DESKTOP_EVENT_KIND_FOCUS_OUT: o->kind = WIN_FOCUS_OUT; break;
    case OSSYS_DESKTOP_EVENT_KIND_WINDOW_CLOSED: o->kind = WIN_CLOSED; win = 0; break;
    case OSSYS_DESKTOP_EVENT_KIND_CLOSE_REQUEST: o->kind = WIN_CLOSE_REQUEST; break;
    case OSSYS_DESKTOP_EVENT_KIND_POINTER_DOWN:
      /* (The BBC has no mouse: the menu button, right or middle, is the desktop's menu. Raw input numbers them 3 and 2.) */
      if (ev->button != 2 && ev->button != 3) continue;
      o->kind = WIN_MENU_BUTTON;
      break;
    case OSSYS_DESKTOP_EVENT_KIND_ITEM_DROP:
      o->kind = WIN_DROP; o->shift = ev->shift;
      snprintf(o->text, sizeof o->text, "%s", ev->text ? ev->text : "");
      break;
    default: continue;
    }
    if (o->kind == WIN_KEY_DOWN || o->kind == WIN_KEY_UP) {
      snprintf(o->code, sizeof o->code, "%s", e->code ? e->code : "");
      snprintf(o->key, sizeof o->key, "%s", e->key ? e->key : "");
      o->mods = e->modifiers;
    }
    n++;
  }
  if (answered && choice) { ossys_drop(choice); choice = 0; }
  return n;
}

#else

int win_open(const char *title) { (void)title; return -1; }
int win_is_open(void) { return 0; }
int win_hidden(void) { return 0; }
void win_present(const uint32_t *fb) { (void)fb; }
void win_set_title(const char *title) { (void)title; }
void win_close(void) {}
void win_answer_quit(int agree) { (void)agree; }
const char *win_option(const char *name) { (void)name; return ""; }
int win_menu(const char *title, const menu_item *items, int n) { (void)title; (void)items; (void)n; return -1; }
int win_choose(const char *title, const char *start, const char *types) { (void)title; (void)start; (void)types; return -1; }
int win_poll(int timeout_ms, win_event *out, int max) { (void)timeout_ms; (void)out; (void)max; return 0; }

#endif
