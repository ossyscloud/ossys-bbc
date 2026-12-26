/* The machine's screen as one OSSys window: a canvas with a pixel surface of 640 x 512 that scales to the window (the
 * Wimp's set-fit: the shape kept, black bars, pixels crisp), raw input for the keys (key-down and key-up with the DOM's
 * code and key). Built natively, for the tests, there is no window.
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#include "beeb.h"
#include <stdio.h>
#include <string.h>

#ifdef __wasm__
#include <ossys/surface.h>
#include <ossys/wimp.h>

static ossys_handle win, wimp;
static int32_t surface;
static uint32_t win_id;

int win_open(const char *title) {
  if (!wimp && ossys_lookup(OSSYS_DESKTOP_WIMP, &wimp) != 0) { wimp = 0; return -1; }
  ossys_desktop_error_t error;
  if (ossys_desktop_wimp_create_canvas(wimp, title, BEEB_W, BEEB_H, &win, &error) != 0) { win = 0; return -1; }
  ossys_desktop_window_id(win, &win_id);
  ossys_desktop_window_set_input(win, true, false);
  { bool fitted; ossys_desktop_window_set_fit(win, true, &fitted); }
  surface = ossys_surface_create(BEEB_W, BEEB_H, OSSYS_SURFACE_RGBX);
  if (surface <= 0 || ossys_surface_attach(win, surface) != 0) { ossys_desktop_window_close(win); win = 0; return -1; }
  ossys_desktop_window_focus(win);
  return 0;
}

int win_is_open(void) { return win != 0; }

void win_present(const uint32_t *fb) {
  if (!win || surface <= 0) return;
  ossys_rect_t r = { 0, 0, BEEB_W, BEEB_H };
  ossys_surface_present(surface, fb, BEEB_W * 4, &r, 1);
}

void win_set_title(const char *title) { if (win) ossys_desktop_window_set_title(win, title); }

int win_poll(int timeout_ms, win_event *out, int max) {
  if (!win) return 0;
  ossys_desktop_input_event_list_t list;
  ossys_desktop_error_t error;
  ossys_release();
  if (ossys_desktop_wimp_poll_input(wimp, timeout_ms, 64, &list, &error) != 0) return 0;
  int n = 0;
  for (uint32_t i = 0; i < list.len && n < max; i++) {
    const ossys_desktop_input_event_t *e = &list.items[i];
    const ossys_desktop_event_t *ev = &e->event;
    if (ev->target != win_id) continue;
    win_event *o = &out[n];
    memset(o, 0, sizeof *o);
    switch (ev->kind) {
    case OSSYS_DESKTOP_EVENT_KIND_KEY_DOWN: o->kind = WIN_KEY_DOWN; break;
    case OSSYS_DESKTOP_EVENT_KIND_KEY_UP: o->kind = WIN_KEY_UP; break;
    case OSSYS_DESKTOP_EVENT_KIND_FOCUS_OUT: o->kind = WIN_FOCUS_OUT; break;
    case OSSYS_DESKTOP_EVENT_KIND_WINDOW_CLOSED: o->kind = WIN_CLOSED; win = 0; break;
    default: continue;
    }
    if (o->kind == WIN_KEY_DOWN || o->kind == WIN_KEY_UP) {
      snprintf(o->code, sizeof o->code, "%s", e->code ? e->code : "");
      snprintf(o->key, sizeof o->key, "%s", e->key ? e->key : "");
      o->mods = e->modifiers;
    }
    n++;
  }
  return n;
}

#else

int win_open(const char *title) { (void)title; return -1; }
int win_is_open(void) { return 0; }
void win_present(const uint32_t *fb) { (void)fb; }
void win_set_title(const char *title) { (void)title; }
int win_poll(int timeout_ms, win_event *out, int max) { (void)timeout_ms; (void)out; (void)max; return 0; }

#endif
